"""Backward flag liveness on lifted CFGs and final translator C.

Every call, opaque transformation and observable exit can inspect all six
bits. Never prune a guest operand, store, DF, x87 or a conditional write.
"""
import re

from xbp_flow import GOTO as _GOTO, IDENT, LABEL as _LABEL

FLAGS = ("cf", "pf", "af", "zf", "sf", "of")
BIT = {f: 1 << i for i, f in enumerate(FLAGS)}
ALL = 63
_NAME = r"(?<![\w>.])(cf|pf|af|zf|sf|of)\b"
_ANY = re.compile(_NAME)
_ASSIGN = re.compile(_NAME + r" = (?!=)")
_COMPOUND = re.compile(_NAME + r" [-+*^|&]= ")
_UNCOND = re.compile(r"^\s*(?:/\* [0-9a-f]+ (?:jmp|ret) \*/ (?:esp \+= \d+u; )?(?:XB_TICK\(\); )?)?"
                     rf"goto\s+{IDENT}\s*;\s*$")
_COND = re.compile(r"\b(?:if|while|for|switch)\b|\?|&&|\|\|")
_ALU = re.compile(r"/\* [0-9a-f]+ (add|adc|sub|sbb|cmp|test|neg|inc|dec|xor|or|and) \*/")
_STORE = re.compile(r"(?<= )" + _NAME + r" = ([^;]+); ")
_PURE = re.compile(r"(?:(?:xb_par|u32|u64|cf|a|b|r)\b|[0-9]+u?|[()~^<>&| ]| \+ | \- |==|!=)+")
_INS = re.compile(r"^    /\* ([0-9a-f]{8}) (\w+) \*/ ")
_NEUTRAL = re.compile(r"^(mov(zx|sx)?|lea|nop|push|pop|leave|ret|j\w+|set\w+|cmov\w+|not|bswap)$")


def prune(text, live):
    """Remove only self-contained, side-effect-free status assignments."""
    if not _ALU.search(text) or _COND.search(text) or not text.endswith(" }"):
        return text

    def drop(m):
        if live & BIT[m[1]] or not _PURE.fullmatch(m[2]):
            return m[0]
        return ""
    text = _STORE.sub(drop, text)
    if "u32 r = " in text and len(re.findall(r"\br\b", text)) == 1:
        text = text[:-1] + "(void)r; }"
    return text


def leaf_flags(text, summary):
    """One reverse topological pass. Result.flags masks use guest EFLAGS positions."""
    from x86core import lift
    live, after = {}, {}
    for pc in sorted(summary.edges, reverse=True):
        succ = summary.edges[pc]
        out = 0 if succ else lift.ALL
        for dest in succ:
            out |= live[dest]
        kind, defined, undefined, read = summary.flags[pc]
        # Conditional writes (e.g. shift by CL) may preserve every incoming bit.
        kill = 0 if kind else defined & ~undefined
        live[pc] = read | (out & ~kill)
        after[pc] = sum(BIT[f] for f in FLAGS if out & getattr(lift, f.upper()))
    lines = text.split("\n")
    for index, line in enumerate(lines):
        m = _INS.match(line)
        if m:
            lines[index] = prune(line, after[int(m[1], 16)])
    return "\n".join(lines)


class Line:
    __slots__ = ("text", "top", "uses", "defs", "succ", "kind")

    def __init__(self, text, top):
        self.text, self.top = text, top
        self.uses = self.defs = 0
        self.succ = []
        self.kind = None


def _brace_delta(s):
    return s.count("{") - s.count("}")


class Func:
    def __init__(self, name, lines):
        self.name, self.ok, self.sj = name, True, []
        self.lines, labels = [], {}
        depth = 0
        body = False
        for raw in lines:
            if not body:
                if raw.strip() == "XB_ENTER(c);":
                    body = True
                    self.entry = len(self.lines)
                continue
            m = _LABEL.match(raw)
            if m:  # C labels have function scope, including inside a block.
                labels[m[1]] = len(self.lines)
            ln = Line(raw, depth == 0 and _brace_delta(raw) == 0)
            depth += _brace_delta(raw)
            if depth < 0:
                break  # the function's closing brace
            self.lines.append(ln)
        if not body:
            self.ok = False
            return
        self.labels = labels
        n = len(self.lines)
        for i, ln in enumerate(self.lines):
            t = ln.text
            if "xb_sj_" in t or "setjmp" in t:
                self.sj.append(i)
            names = [m[1] for m in _ANY.finditer(t)]
            targets = [m[1] for m in _ASSIGN.finditer(t)]
            for f in set(names):
                if names.count(f) > targets.count(f):
                    ln.uses |= BIT[f]
            for m in _COMPOUND.finditer(t):
                ln.uses |= BIT[m[1]]
            if ln.top and not _COND.search(t) and "XB_SAVE" not in t and "XB_LOAD" not in t and "goto" not in t:
                ln.defs = sum(BIT[f] for f in set(targets))
            for m in _GOTO.finditer(t):
                ln.succ.append(labels.get(m[1], -1))
            ins = _INS.match(t)
            if t.strip() == "XB_SAVE(c);" and i and self.lines[i - 1].text.strip() == "xb_out:":
                ln.kind = "ret"
            elif (not ln.top or "XB_SAVE" in t or "XB_LOAD" in t or "XB_TICK" in t or
                  "return;" in t or (not _LABEL.match(t) and not (ins and (_ALU.search(t) or _NEUTRAL.match(ins[2]))))):
                ln.kind = "barrier"
            # A jump inside a conditional block can be skipped. Keep the
            # fallthrough unless the entire top-level line must transfer.
            terminal = ln.top and (("return;" in t and not _COND.search(t)) or _UNCOND.match(t))
            if not terminal and i + 1 < n:
                ln.succ.append(i + 1)
        if any(s < 0 for ln in self.lines for s in ln.succ):
            self.ok = False

    def solve(self):
        if not self.ok or self.sj:
            return ALL
        preds = [[] for _ in self.lines]
        for i, line in enumerate(self.lines):
            for j in line.succ:
                preds[j].append(i)
        self.live = [0] * len(self.lines)
        work = list(range(len(self.lines)))
        while work:
            i = work.pop()
            line = self.lines[i]
            out = self.after(line)
            if line.kind or not line.succ:
                value = ALL
            else:
                value = line.uses | (out & ~line.defs)
            if value != self.live[i]:
                self.live[i] = value
                work.extend(preds[i])
        return self.live[0] if self.live else ALL

    def after(self, line):
        bits = 0
        for j in line.succ:
            bits |= self.live[j]
        return bits

    def rewrite(self):
        return [prune(line.text, self.after(line)) if not line.kind and line.succ and line.defs else line.text
                for line in self.lines]


_LOCAL = re.compile(r"(?<![\w>.])(cf|pf|af|zf|sf|of|df)\b(?! \^?= )")
_FULL = re.compile(r"\bXB_(?:SAVE|LOAD)\(")
_COMMENT = re.compile(r"/\*.*?\*/", re.S)


def declare(text):
    """Bind only the flag locals the final body reads. rewrite() can prune every use of one where no exit stores it."""
    head, enter, body = text.partition("XB_ENTER(c);")
    if not enter or "XB_ENTER(c);" in body or _FULL.search(body):
        return text  # a full save or load names all of them
    code = _COMMENT.sub("", body)
    read = set(_LOCAL.findall(code))
    names = FLAGS + ("df",)
    if read == set(names):
        return text
    # A flag that is only assigned (one value stored to several flags) keeps its local, marked as unread.
    unread = [f for f in names if f not in read and re.search(rf"(?<![\w>.]){f}\b", code)]
    kept = [f"{f} = (c)->{f}" for f in names if f in read or f in unread]
    line = "XB_ENTER_GPRS(c);" + (f" u32 {', '.join(kept)};" if kept else "")
    return head + line + "".join(f" (void){f};" for f in unread) + body


def run(texts, quiet=False):
    funcs = {}
    for stem, text in texts.items():
        lines = text.split("\n")
        for i, line in enumerate(lines):
            m = re.fullmatch(r"void xb_fn_([0-9a-f]{8})\(XbCpu \*c\)", line)
            if m:
                addr = int(m[1], 16)
                f = Func(addr, lines[i:])
                if f.ok and not f.sj and text.count("XB_ENTER(c);") == 1:
                    f.stem, f.source = stem, lines
                    funcs[addr] = f
                break
    changes = {}
    for f in funcs.values():
        f.solve()
        body = f.rewrite()
        if body != [line.text for line in f.lines]:
            start = next(i for i, ln in enumerate(f.source) if ln.strip() == "XB_ENTER(c);") + 1
            changes[f.stem] = "\n".join(f.source[:start] + body + f.source[start + len(f.lines):])
    if not quiet:
        print(f"flags: dead stores removed in {len(changes)} units")
    return changes
