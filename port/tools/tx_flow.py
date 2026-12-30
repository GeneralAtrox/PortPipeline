"""The control flow of one judged translator body, and a forward "holds on every path" analysis over it.

graph(code, start, end) parses the statements of a body the translator wrote (blocks, if/else, while, do, for (;;), switch,
labels, goto, break, continue, return and plain statements) into nodes, one per statement or condition, with their
successors. Anything else in it (a preprocessor line, a string, another for header, a label that is the arm of an if)
raises Unknown, and the caller leaves that function as it is. solve() runs a transfer function to its fixed point: a
node's state is the meet of the states its predecessors leave, so a fact in it holds however the node was reached.

Nearest existing: nativiser_wait_flow.py - it follows one candidate loop's reads by regular expressions, with no graph of
the whole body; a value kept in a local needs every path to a read, gotos and loop back edges included.
"""
import re

WORD = re.compile(r"[A-Za-z_]\w*")
SPACE = re.compile(r"\s*")
LABEL = re.compile(r"([A-Za-z_]\w*)\s*:(?!:)")
CASE = re.compile(r"case\b[^:;{}]*:|default\s*:")
FOREVER = re.compile(r"\(\s*;\s*;\s*\)")
OPEN, CLOSE = "([{", ")]}"


class Unknown(Exception):
    pass


class Node:
    __slots__ = ("start", "end", "succ")

    def __init__(self, start, end):
        self.start, self.end, self.succ = start, end, []


class _Parser:
    def __init__(self, code, end):
        self.code, self.end, self.nodes, self.labels, self.gotos = code, end, [], {}, []

    def node(self, start, end, preds):
        n = len(self.nodes)
        self.nodes.append(Node(start, end))
        self.link(preds, n)
        return n

    def link(self, preds, n):
        for p in preds:
            if n not in self.nodes[p].succ:
                self.nodes[p].succ.append(n)

    def skip(self, i):
        return SPACE.match(self.code, i).end()

    def until(self, i, stop):
        """The index of the first stop character outside any bracket from i."""
        depth = 0
        while i < self.end:
            c = self.code[i]
            if c == stop and depth == 0:
                return i
            if c in OPEN:
                depth += 1
            elif c in CLOSE:
                depth -= 1
                if depth < 0:
                    break
            i += 1
        raise Unknown(f"no {stop}")

    def paren(self, i):
        i = self.skip(i)
        if self.code[i] != "(":
            raise Unknown("no condition")
        return i, self.until(i + 1, ")") + 1

    def block(self, i, preds, ctx):
        while True:
            i = self.skip(i)
            if i >= self.end:
                raise Unknown("open block")
            if self.code[i] == "}":
                return i + 1, preds
            i, preds = self.statement(i, preds, ctx, True)

    def statement(self, i, preds, ctx, inside=False):
        """(index after it, the nodes control leaves it from). ctx: {"break", "continue": lists, "switch": [node, default]}"""
        i, code = self.skip(i), self.code
        if code[i] == "{":
            return self.block(i + 1, preds, ctx)
        if code[i] == ";":
            return i + 1, preds
        m = WORD.match(code, i)
        word, at = (m.group(0), m.end()) if m else ("", i)
        if word in ("case", "default"):
            m = CASE.match(code, i)
            if not m or not inside or not ctx.get("switch"):
                raise Unknown("case")
            ctx["switch"][1] |= word == "default"
            return m.end(), [self.node(i, i, [*preds, ctx["switch"][0]])]
        if word and word not in ("return", "goto") and (m := LABEL.match(code, i)):
            if not inside or word in self.labels:
                raise Unknown("label")
            self.labels[word] = self.node(i, i, preds)
            return m.end(), [self.labels[word]]
        if word in ("if", "while", "for", "do", "switch"):
            return getattr(self, "s_" + word)(at, preds, ctx)
        if word == "else":
            raise Unknown("else")
        end = self.until(i, ";")
        n = self.node(i, end, preds)
        if word == "return":
            return end + 1, []
        if word == "goto":
            self.gotos.append((n, code[at:end].strip()))
            return end + 1, []
        if word in ("break", "continue"):
            if word not in ctx:
                raise Unknown(word)
            ctx[word].append(n)
            return end + 1, []
        return end + 1, [n]

    def s_if(self, i, preds, ctx):
        a, b = self.paren(i)
        c = self.node(a, b, preds)
        i, out = self.statement(b, [c], ctx)
        j = self.skip(i)
        m = WORD.match(self.code, j)
        if not m or m.group(0) != "else":
            return i, [*out, c]
        i, other = self.statement(m.end(), [c], ctx)
        return i, out + other

    def s_while(self, i, preds, ctx):
        a, b = self.paren(i)
        c, sub = self.node(a, b, preds), {**ctx, "break": [], "continue": []}
        i, out = self.statement(b, [c], sub)
        self.link(out + sub["continue"], c)
        return i, [c, *sub["break"]]

    def s_for(self, i, preds, ctx):
        m = FOREVER.match(self.code, self.skip(i))
        if not m:
            raise Unknown("for")
        head, sub = self.node(i, i, preds), {**ctx, "break": [], "continue": []}
        i, out = self.statement(m.end(), [head], sub)
        self.link(out + sub["continue"], head)
        return i, sub["break"]

    def s_do(self, i, preds, ctx):
        head, sub = self.node(i, i, preds), {**ctx, "break": [], "continue": []}
        i, out = self.statement(i, [head], sub)
        i = self.skip(i)
        m = WORD.match(self.code, i)
        if not m or m.group(0) != "while":
            raise Unknown("do")
        a, b = self.paren(m.end())
        c = self.node(a, b, out + sub["continue"])
        self.link([c], head)
        return self.until(b, ";") + 1, [c, *sub["break"]]

    def s_switch(self, i, preds, ctx):
        a, b = self.paren(i)
        c, sub = self.node(a, b, preds), {**ctx, "break": []}
        sub["switch"] = [c, False]
        i, out = self.statement(b, [c], sub)  # code before the first case is never run: an edge too many, never too few
        return i, out + sub["break"] + ([] if sub["switch"][1] else [c])


def graph(code, start, end):
    """The nodes of the body code[start:end] (between its braces, comments already blanked); node 0 is its entry."""
    if re.search(r"[#\"'\\]", code[start:end]):
        raise Unknown("preprocessor line or string")
    p = _Parser(code, end)
    preds, i = [p.node(start, start, [])], start
    while (i := p.skip(i)) < end:
        i, preds = p.statement(i, preds, {}, True)
    for n, name in p.gotos:
        if name not in p.labels:
            raise Unknown("goto")
        p.link([n], p.labels[name])
    return p.nodes


def solve(nodes, first, transfer, meet):
    """Each node's state before it (None: never reached), from the entry's (first): transfer(i, state) is the state after
    node i, meet(a, b) what holds in both. meet must only ever lose facts."""
    before, work, queued = [None] * len(nodes), [0], {0}
    before[0] = first
    while work:
        i = work.pop()
        queued.discard(i)
        after = transfer(i, before[i])
        for s in nodes[i].succ:
            new = after if before[s] is None else meet(before[s], after)
            if new != before[s]:
                before[s] = new
                if s not in queued:
                    queued.add(s)
                    work.append(s)
    return before


def body_span(code):
    """(start, end) inside the braces of a judged file's body(), comments blanked; None without one."""
    m = re.search(r"\bstatic\s+\w+\s+body\(\s*u32 sp\b[^;{}]*\)\s*\{", code)
    if not m:
        return None
    depth, i = 1, m.end()
    for t in re.compile(r"[{}]").finditer(code, i):
        depth += 1 if t.group(0) == "{" else -1
        if depth == 0:
            return m.end(), t.start()
    return None
