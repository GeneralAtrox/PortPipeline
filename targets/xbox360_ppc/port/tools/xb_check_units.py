"""Which translated functions can wait in a loop that never gives up a serial check run's turn (XB_SERIAL=1, runtime/xb_serial.h).

A turn passes at a guest call or a blocking wait. A loop with neither holds it for ever, so the thread the loop waits for never runs. This finds
every such loop from the generated C alone, so no list is kept by hand:
  plain        a cycle with no guest call and no guest store that waits on a load from an address the cycle does not change
  clock        a cycle with no guest call and no guest store that reads the time base
  reservation  any lwarx / ldarx (its store is conditional, so its loops are taken whole)
and, for the record only, counted: a cycle that loads nothing else but also counts, so it ends by itself on every run alike.
A build with XB_CHECK_UNITS=1 compiles exactly the first three with runtime/xb_check_resv.h (xb_build_flags.compile_groups). Being listed changes no
result: the header only hands the turn on once a thread has loaded the same few words, unchanged, SERIAL_SPIN times with no call or store between.
A loop that stores on every pass is not listed; the check run's watchdog (runtime/xb_serial_watch.h) names it if it ever stalls.

  py -3.12 xb_check_units.py GEN [--json FILE] [--list]

Nearest existing: xb_build_flags.polls - it picks an optimisation level loop by loop from the text and skips byte loads, barriers and a loop that
calls on some other path; xb_vlive.graph - its control-flow graph fences loops off instead of following them.
"""
import argparse
from concurrent.futures import ProcessPoolExecutor
import json
import os
from pathlib import Path
import re
import sys

HOLDS = ("reservation", "plain", "clock")
RESERVE = re.compile(r"\btc_l[wd]arx\(")
LOAD = re.compile(r"\b(?:rd(?:8|16r?|32r?|64|f32|f64)|xb_stack_rd\w+|px_lfs)\(")
CLOCK = re.compile(r"\btc_timebase\(")
# A guest call reaches the safe point (a direct leaf edge too: xb_leaf_ready refuses it on a check run). A store is progress.
FENCE = re.compile(r"\b(?:tc_callf?|xb_tc_call\w*|xb_leaf_ready|fn_[0-9a-f]{8}\w*|xg_\w+|trap|wr\w+|xb_stack_wr\w+|xv_st\w*|tc_st[wd]cx|tc_dcb\w*)\(")
LOOP = re.compile(r"\b(?:while|for|goto)\b")
NOISE = re.compile(r"/\*.*?\*/|//[^\n]*|\"(?:[^\"\\\n]|\\.)*\"|'(?:[^'\\\n]|\\.)*'|^[ \t]*#(?:[^\n]*\\\n)*[^\n]*", re.S | re.M)
WORD = re.compile(r"\s*([A-Za-z_]\w*)?")
NAME = re.compile(r"\b[A-Za-z_]\w*")
SET = re.compile(r"\b([A-Za-z_]\w*)(?:\.\w+|\[[^\]]*\])*\s*(<<|>>|[-+*/%|&^])?=(?!=)(.*)", re.S)
STEP = re.compile(r"\b(\w+)\s*(?:\+\+|--)|(?:\+\+|--)\s*(\w+)")
BODY = re.compile(r"\)\s*\{")


class Flow:
    """A function body as a graph: text[n] is what node n does, to[n] the nodes that may follow. The grammar is emit.py's and emit.compact's."""

    def __init__(self, src, at):
        self.src, self.text, self.to, self.labels, self.switches = src, [], [], {}, []
        self.end = self.stmt(at, self.node(), self.node(), None, None)

    def node(self, text=""):
        self.text.append(text)
        self.to.append([])
        return len(self.text) - 1

    def label(self, name):
        if name not in self.labels:
            self.labels[name] = self.node()
        return self.labels[name]

    def bracket(self, at):
        """(what the brackets from AT on hold, the index after them)"""
        at = self.src.index("(", at)
        depth, i = 0, at
        while True:
            depth += {"(": 1, ")": -1}.get(self.src[i], 0)
            i += 1
            if not depth:
                return self.src[at + 1:i - 1].strip(), i

    def test(self, node, cond, yes, no):
        if cond != "0":
            self.to[node].append(yes)
        if cond not in ("1", ""):
            self.to[node].append(no)

    def stmt(self, i, a, b, brk, cont):
        """The statement at I, from node A to node B; the index after it"""
        src, to = self.src, self.to
        m = WORD.match(src, i)
        word, i = m[1], m.end()
        if not word:
            if src[i] == ";":
                to[a].append(b)
                return i + 1
            if src[i] == "{":
                i += 1
                while True:
                    i = WORD.match(src, i).start(1) if WORD.match(src, i)[1] else WORD.match(src, i).end()
                    if src[i] == "}":
                        to[a].append(b)
                        return i + 1
                    after = self.node()
                    i = self.stmt(i, a, after, brk, cont)
                    a = after
            i = m.start()
        if word == "if":
            cond, i = self.bracket(i)
            n, yes = self.node(cond), self.node()
            to[a].append(n)
            to[n].append(yes)
            i = self.stmt(i, yes, b, brk, cont)
            m = WORD.match(src, i)
            if m[1] != "else":
                to[n].append(b)
                return i
            no = self.node()
            to[n].append(no)
            return self.stmt(m.end(), no, b, brk, cont)
        if word == "while":
            cond, i = self.bracket(i)
            n, body = self.node(cond), self.node()
            to[a].append(n)
            self.test(n, cond, body, b)
            return self.stmt(i, body, n, b, n)
        if word == "do":
            body, n = self.node(), self.node()
            to[a].append(body)
            i = self.stmt(i, body, n, b, n)
            self.text[n], i = self.bracket(i)
            self.test(n, self.text[n], body, b)
            return src.index(";", i) + 1
        if word == "for":
            parts, i = self.bracket(i)
            first, cond, last = (p.strip() for p in parts.split(";"))
            start, n, step, body = self.node(first), self.node(cond), self.node(last), self.node()
            to[a].append(start)
            to[start].append(n)
            self.test(n, cond or "1", body, b)
            to[step].append(n)
            return self.stmt(i, body, step, b, step)
        if word == "switch":
            cond, i = self.bracket(i)
            n = self.node(cond)
            to[a].append(n)
            self.switches.append([n, False])
            i = self.stmt(i, self.node(), b, b, cont)
            if not self.switches.pop()[1]:
                to[n].append(b)
            return i
        if word in ("case", "default"):
            to[self.switches[-1][0]].append(b)
            to[a].append(b)
            self.switches[-1][1] |= word == "default"
            return src.index(":", i) + 1
        if word in ("break", "continue"):
            to[a].append(brk if word == "break" else cont)
            return src.index(";", i) + 1
        if word == "goto":
            name = WORD.match(src, i)
            to[a].append(self.label(name[1]))
            return src.index(";", i) + 1
        if word and re.compile(r"\s*:(?!:)").match(src, i):
            to[self.label(word)].append(b)
            to[a].append(b)
            return src.index(":", i) + 1
        stop = src.index(";", i)
        n = self.node(src[m.start():stop].strip())
        to[a].append(n)
        if word != "return":
            to[n].append(b)
        return stop + 1


def cycles(to, keep):
    """The strongly connected sets of the nodes in KEEP that hold a cycle (Tarjan, without recursion)"""
    index, low, on, stack, out = {}, {}, set(), [], []
    for root in keep:
        if root in index:
            continue
        work = [(root, iter(to[root]))]
        index[root] = low[root] = len(index)
        stack.append(root)
        on.add(root)
        while work:
            n, more = work[-1]
            for k in more:
                if k not in keep:
                    continue
                if k not in index:
                    index[k] = low[k] = len(index)
                    stack.append(k)
                    on.add(k)
                    work.append((k, iter(to[k])))
                    break
                if k in on:
                    low[n] = min(low[n], index[k])
            else:
                work.pop()
                if work:
                    low[work[-1][0]] = min(low[work[-1][0]], low[n])
                if low[n] == index[n]:
                    part = set()
                    while n not in part:
                        part.add(stack.pop())
                    on -= part
                    if len(part) > 1 or n in to[n]:
                        out.append(part)
    return out


def waits(flow, part):
    """plain when only another thread's store can end the cycle: it loads from an address it does not move, and no way out of it tests a value it
    moves. counted when a way out does but every load is from such an address: a wait with a countdown, or a sum over registers. Else None."""
    texts, sets = [flow.text[n] for n in part if flow.text[n]], {}
    for s in texts:
        for m in STEP.finditer(s):
            sets.setdefault(m[1] or m[2], []).append(None)
        if m := SET.match(s):
            sets.setdefault(m[1], []).append(None if m[2] else set(NAME.findall(m[3])))
    still, grown = set(), True   # still: set only from names the cycle does not set, or from still ones. A name set from itself never is
    while grown:
        free = {n for n, by in sets.items() if n not in still and None not in by and all(x in still or x not in sets for e in by for x in e)}
        still, grown = still | free, bool(free)
    moving = sets.keys() - still
    steady = roaming = 0
    for s in texts:
        for m in LOAD.finditer(s):
            depth, i = 1, m.end()
            while depth:
                depth += {"(": 1, ")": -1}.get(s[i], 0)
                i += 1
            if moving.isdisjoint(NAME.findall(s[m.end():i - 1])):
                steady += 1
            else:
                roaming += 1
    ways_out = [flow.text[n] for n in part if any(k not in part for k in flow.to[n])]
    if steady and all(moving.isdisjoint(NAME.findall(s)) for s in ways_out):
        return "plain"
    return "counted" if steady and not roaming else None


def loops(text):
    """The kinds of turn-holding loop in one generated file: a set of plain, clock, reservation, counted"""
    found = {"reservation"} if RESERVE.search(text) else set()
    if not LOOP.search(text) or not (LOAD.search(text) or CLOCK.search(text)):
        return found
    src, at = NOISE.sub(lambda m: "0" if m[0][0] in "\"'" else " ", text), 0
    while (m := BODY.search(src, at)):
        flow = Flow(src, m.end() - 1)
        at = flow.end
        keep = {n for n, s in enumerate(flow.text) if not FENCE.search(s)}
        todo = cycles(flow.to, keep)
        while todo:
            part = todo.pop()
            texts = [flow.text[n] for n in part if flow.text[n]]
            if any(CLOCK.search(s) for s in texts):
                found.add("clock")
            kind = waits(flow, part)
            if kind:
                found.add(kind)
            if kind == "plain":
                continue
            # An inner loop can wait on what an outer one moves: take the outer loop's way in out, and look again
            into = {k for n in keep - part for k in flow.to[n] if k in part} | {k for n, s in enumerate(flow.text) if n not in keep for k in flow.to[n] if k in part}
            todo += cycles(flow.to, part - {min(into or part)})
    return found


def holds(kinds):
    """Whether a unit of these kinds can hold the turn for ever"""
    return not set(HOLDS).isdisjoint(kinds)


def scan(path):
    sys.setrecursionlimit(100000)
    return sorted(loops(Path(path).read_text(encoding="utf-8", errors="replace")))


def units(paths, jobs=0):
    """{path: [kinds]} of the paths with a loop of any kind"""
    paths = [str(p) for p in paths]
    if len(paths) < 256:
        rows = [scan(p) for p in paths]
    else:
        with ProcessPoolExecutor(jobs or max(1, min(16, (os.cpu_count() or 2) // 2))) as pool:
            rows = list(pool.map(scan, paths, chunksize=64))
    return {p: kinds for p, kinds in zip(paths, rows) if kinds}


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("gen", type=Path, help="a build's gen/ folder")
    ap.add_argument("--json", type=Path, help="write {unit: [kinds]} here")
    ap.add_argument("--list", action="store_true", help="print each unit with a plain or clock loop")
    a = ap.parse_args()
    files = sorted(a.gen.glob("fn_*.c"))
    found = {Path(p).stem: kinds for p, kinds in units(files).items()}
    print("%d functions: %d to compile for a serial check run (%s), %d with a counted loop left as they are" % (
        len(files), sum(holds(k) for k in found.values()), ", ".join("%d %s" % (sum(k in v for v in found.values()), k) for k in HOLDS),
        sum("counted" in v for v in found.values())))
    if a.list:
        print("\n".join("%s %s" % (n, " ".join(k)) for n, k in found.items() if set(k) & {"plain", "clock"}))
    if a.json:
        a.json.write_text(json.dumps(found, indent=1) + "\n", encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
