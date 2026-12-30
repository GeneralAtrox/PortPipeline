"""Whole-program facts for the fast form of generated functions (w32_fast.py).
Nearest existing: x86core/func.py emits each instruction with every flag. It
has no view across calls, so the C compiler must keep all of them alive.
"""
import re

import w32_fsw

GPR = ("eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi")
BITS = {reg: 1 << i for i, reg in enumerate(GPR)}
REG = re.compile(r"\b(" + "|".join(GPR) + r")\b")
FLAG = {"cf": 1, "pf": 4, "af": 16, "zf": 64, "sf": 128, "of": 2048}
STATE = (*GPR, "df", *FLAG)
SEGMENT = re.compile(r"if \((?:ecx && )?\(c->seg_null & (\d+)u\)\) "
                     r"\{ XB_SAVE\(c\); xb_segment_fault\(c\); return; \} ")
GOTO = re.compile(r"goto (L_[0-9a-f]{8});")
TARGET = re.compile(r"xb_call\(c, 0x([0-9a-f]+)u\)")
WRITTEN = re.compile(r"\b(%s)\b(?= (?:=(?!=)|[-+]=)|--|\+\+)" % "|".join(STATE))
CONDITION = {"o": "of", "b": "cf", "e": "zf", "be": "(cf | zf)", "s": "sf", "p": "pf",
             "l": "(sf ^ of)", "le": "(zf | (sf ^ of))"}
EXIT = re.compile(r"\b(?:rd|wr|XB_RD)\d+\(|XB_SAVE|while")
INVERSE = {"no": "o", "ae": "b", "ne": "e", "a": "be", "ns": "s", "np": "p", "ge": "l", "g": "le"}


def multiline_switch(source):
    return "{ u32 t;\n" in source and " jmp */ " in source


def instruction_lines(source):
    """The checked jump table is one instruction, including the bounds
    trap, table load, tick, per-index cases and bad-target trap. Never
    split it across fragments or assign a resume index to a case arm."""
    if not multiline_switch(source):
        return source
    lines, depth = [], 0
    for line in source.splitlines():
        if depth:
            lines[-1] += " " + line.strip()
        else:
            lines.append(line)
            if " jmp */ " not in line or not line.endswith("{ u32 t;"):
                continue
        depth += line.count("{") - line.count("}")
        if depth < 0:
            raise ValueError("invalid checked switch")
    if depth:
        raise ValueError("unterminated checked switch")
    return "\n".join(lines)


class Step:
    """One guest instruction. at is its resume index in the precise form."""
    __slots__ = ("addr", "mn", "ins", "size", "text", "labels", "at", "use", "define", "flow",
                 "gotos", "ends", "target", "after", "before", "segments", "indirect", "fsw")


def parse(result):
    """The body of a lifted function, one step per line of the precise form."""
    lines = instruction_lines(result.c).splitlines()
    start = lines.index("    XB_ENTER(c);") + 1
    if "const XbCxxOwner xb_cxx_owner_" in result.c:
        # Owner descriptors dispatch to the precise form by VA, never through
        # a synthetic Step. Keep the same 1-based resume indices as units().
        start = lines.index("    }", lines.index("    switch (entry) {", start))+1
    end = lines.index("xb_out:") if "xb_out:" in lines else len(lines) - 1
    steps, labels, at = [], [], 0
    for line in lines[start:end]:
        if line.startswith("L_"):
            labels.append(line[:-1])
            continue
        at += 1
        s = Step()
        m = re.fullmatch(r"    /\* ([0-9a-f]{8}) (\w+) \*/ (.*)", line)
        s.addr, s.mn, s.text = (int(m[1], 16), m[2], m[3]) if m else (None, "raw", line.strip())
        s.text = re.sub(r" /\* falls into the next function \*/$", "", s.text)
        s.ins = result.walk.insns[s.addr] if m else None
        s.size = s.ins.size if m else 0
        kind, defined, _, s.use = result.flags[s.addr] if m else (0, 0, 0, 0)
        s.define = 0 if kind else defined
        s.segments = 0
        guard = SEGMENT.match(s.text)
        if guard:
            s.segments, s.text = int(guard[1]), s.text[guard.end():]
        s.labels, labels, s.at = labels, [], at
        s.gotos = GOTO.findall(s.text)
        s.ends = (s.mn in ("jmp", "ret", "raw") or s.text.endswith("return;") or
                  bool(re.search(r"\bgoto L_[0-9a-f]{8};$", s.text)))
        target = TARGET.search(s.text)
        s.target = int(target[1], 16) if target else None
        s.indirect = "xb_calli(" in s.text
        s.flow = bool(s.gotos or s.ends or s.target is not None or "return;" in s.text or "XB_LOAD" in s.text)
        s.before = s.after = 0
        steps.append(s)
    return steps


def width(op):
    return op[5] if op[0] == "m" else op[2]


def compare(cc, kind, bits, name):
    """A condition straight from the operands of its only definition."""
    negate = cc in INVERSE
    cc = INVERSE.get(cc, cc)
    if cc not in CONDITION or cc in "op":
        return None
    signed = {8: "(s8)", 16: "(s16)", 32: "(s32)"}[bits]
    if kind == "sub":
        a, b = f"fa{name}", f"fb{name}"
        text = {"e": f"{a} == {b}", "b": f"{a} < {b}", "be": f"{a} <= {b}",
                "l": f"{signed}{a} < {signed}{b}", "le": f"{signed}{a} <= {signed}{b}",
                "s": f"{signed}({a} - {b}) < 0"}[cc]
    else:
        r = f"fa{name}"
        if kind == "logic":
            text = {"e": f"{r} == 0", "b": "", "be": f"{r} == 0", "l": f"{signed}{r} < 0",
                    "le": f"{signed}{r} <= 0", "s": f"{signed}{r} < 0"}[cc]
        elif cc in "es":
            text = f"{r} == 0" if cc == "e" else f"{signed}{r} < 0"
        else:
            return None
    return text and (f"!({text})" if negate else text)


def definition(s):
    """(kind, width) of an arithmetic step whose result can be kept."""
    if s.mn in ("cmp", "sub"):
        return "sub", width(s.ins.ops[0])
    if s.mn in ("and", "or", "xor", "test"):
        return "logic", width(s.ins.ops[0])
    if s.mn in ("add", "inc", "dec", "shl", "shr", "sar") and s.define & 64:
        return "result", width(s.ins.ops[0])
    return None


def fuse(steps):
    """Read a comparison's operands instead of its flags. Only within
    straight-line code, where a single definition reaches the reader and no
    check between them can enter the precise form, which reads the flags."""
    last, names = None, []
    for s in steps:
        if s.labels:
            last = None
        cc = next((s.mn[len(p):] for p in ("j", "set", "cmov") if s.mn.startswith(p) and s.use), None)
        leaves = EXIT.search(s.text)
        if cc and last and s.use & ~last[0].define == 0 and not leaves:
            head, kind, bits = last
            name = str(head.at)
            text = compare(cc, kind, bits, name)
            key = INVERSE.get(cc, cc)
            old = ("!" if cc in INVERSE else "") + CONDITION.get(key, "?")
            found = f"if ({old})" if not s.mn.startswith("set") else old
            if text and s.text.count(found) == 1 and re.search(r"u32 r = [^;]*; ", head.text):
                if s.mn.startswith("set"):
                    s.text = re.sub(r"\(u32\)\(%s(?: != 0)?\)" % re.escape(old), lambda _: f"(u32)({text})", s.text)
                    done = text in s.text
                else:
                    s.text = s.text.replace(found, f"if ({text})")
                    done = True
                if done:
                    s.use = 0
                    if name not in names:
                        names.append(name)
                        keep = f"fa{name} = a; fb{name} = b; " if kind == "sub" else f"fa{name} = r; "
                        head.text = re.sub(r"(u32 r = [^;]*; )", lambda m: m[1] + keep, head.text, count=1)
        if s.define:
            shape = definition(s)
            last = (s, *shape) if shape else None
        elif s.flow and not s.gotos or leaves:
            last = None
        elif s.ins is not None and (s.mn in ("shl", "shr", "sar", "rol", "ror", "rcl", "rcr", "sahf") or
                                    re.search(r"\b(?:cf|zf|sf|of|pf|af) = ", s.text)):
            last = None
    return names


class Program:
    """Least fixed point of flag liveness over all direct and indirect calls.
    Arithmetic flags no guest instruction can read are not materialized. A
    fault CONTEXT consequently defines only the flags that are still live."""

    def __init__(self):
        self.functions, self.fused, self.uses, self.exits = {}, {}, {}, {}
        self.any_use = self.any_exit = 0
        self.gpr_in, self.gpr_mod, self.segments = {}, {}, {}
        self.opaque, self.cacheable, self.leaves = set(), set(), {}
        self.taken = None
        self.dead_fsw = {}
        self.checked = set()  # non-executable leaves require w_invoke even on direct calls

    def inspect(self, addr, steps, source, saves, candidate):
        if (addr in self.checked or addr in saves or multiline_switch(source)
                or "xb_cxx_owner_" in source or "xb_seh_owner_" in source
                or "xb_part_sp" in source or source.count("XB_ENTER(c);") != 1
                or any(s.target in saves for s in steps)):
            self.opaque.add(addr)
        else:
            leaf = candidate(addr, steps)
            if leaf is not None:
                self.leaves[addr] = leaf

    def registers(self, callers):
        """May-read and may-write, with unconditional kills only on the
        straight-line prefix. Keep a full context for any escaping subtree.
        Arbitrary stores and stack rewrites can redirect RET to w_continue.
        A backwards edge can park in w_tick even without any guest call."""
        pending = []
        for addr, steps in self.functions.items():
            segments = 0
            for s in steps:
                segments |= s.segments
            self.segments[addr] = segments
            incoming = modified = killed = 0
            prefix = True
            for s in steps:
                direct = s.target in self.functions and s.target not in self.checked
                if (addr in self.opaque or s.indirect or s.mn == "raw" or
                    s.target is not None and not direct or "XB_TICK" in s.text or
                    "setjmp" in s.text or "w_msvc_transfer" in s.text or
                    not direct and ("XB_SAVE" in s.text or "XB_LOAD" in s.text or
                                    "xb_import" in s.text or "wr" in s.text) or
                    s.mn not in ("call", "ret") and re.search(r"\besp (?:[-+]?=)", s.text)):
                    incoming = modified = 255
                    break
                # A conditional write may be bypassed, so its old value must
                # also be available for a reload at the caller.
                prefix &= not s.labels and not s.flow
                text = s.text
                dst = re.match(r"^(e\w\w) = (.*);$", text) if prefix and s.mn == "mov" else None
                for name in REG.findall(dst[2] if dst else text):
                    incoming |= BITS[name] & ~killed
                for m in WRITTEN.finditer(text):
                    modified |= BITS.get(m[1], 0)
                if dst:
                    killed |= BITS.get(dst[1], 0)
            self.gpr_in[addr], self.gpr_mod[addr] = incoming, modified
            pending.append(addr)
        # Each bit only rises. Propagate the full barrier through recursion
        # and through tail calls, even across multi-module call chains.
        while pending:
            callee = pending.pop()
            for caller in callers.get(callee, ()):
                use = self.gpr_in[caller] | self.gpr_in[callee]
                mod = self.gpr_mod[caller] | self.gpr_mod[callee]
                segments = self.segments[caller] | self.segments[callee]
                if (use, mod, segments) != (self.gpr_in[caller], self.gpr_mod[caller], self.segments[caller]):
                    self.segments[caller] = segments
                    self.gpr_in[caller], self.gpr_mod[caller] = use, mod
                    pending.append(caller)

    def add(self, addr, steps, fused=()):
        w32_fsw.classify(steps)
        # Fusion is the final operand consumer. Release decoded instructions
        # before solving the graph for a multi-million-instruction bundle.
        for s in steps:
            s.ins = None
        self.functions[addr], self.fused[addr] = steps, fused
        self.uses[addr] = self.exits[addr] = 0

    def blocks(self, steps):
        where, starts = {}, [0]
        for i, s in enumerate(steps):
            for label in s.labels:
                where[label] = i
            if i and (s.labels or steps[i-1].flow):
                starts.append(i)
        for a, b in zip(starts, [*starts[1:], len(steps)]):
            last = steps[b-1]
            succ = [where[g] for s in steps[a:b] for g in s.gotos]
            if not last.ends and b < len(steps):
                succ.append(b)
            yield a, b, succ

    def solve(self):
        graphs = {a: list(self.blocks(steps)) for a, steps in self.functions.items()}
        pending = set(self.functions)
        callers = {}
        for a, steps in self.functions.items():
            for s in steps:
                if s.target is not None:
                    callers.setdefault(s.target, set()).add(a)
            # Only reads before a local kill are unconditional lower bounds.
            # An indirect call terminates its block, so seed its return demand
            # from the start of each successor, never from the call's inputs.
            graph = graphs[a]
            returns = {n for _, hi, succ in graph if steps[hi-1].indirect for n in succ}
            for lo, hi, _ in graph:
                if lo and lo not in returns:
                    continue
                live = 0
                for s in reversed(steps[lo:hi]):
                    live = (live & ~s.define) | s.use
                if lo in returns:
                    self.any_exit |= live
                if not lo and (self.taken is None or a in self.taken):
                    self.any_use |= live
        self.registers(callers)
        self.dead_fsw = w32_fsw.solve(self, graphs, callers)
        while pending:
            again = set()
            for a in sorted(pending):
                before = self.uses[a]
                changed, wide = self.local(a, graphs[a])
                again |= changed & self.functions.keys()
                if self.uses[a] != before:
                    again |= callers.get(a, set())
                    if self.uses[a] & ~self.any_use and (self.taken is None or a in self.taken):
                        self.any_use |= self.uses[a]
                        wide = True
                if wide:
                    again |= self.functions.keys()
            pending = again

    def local(self, addr, graph):
        steps, inputs = self.functions[addr], {}
        exit_live = self.exits[addr] | self.any_exit
        changed, wide = set(), False

        def leave(target, live):
            if live & ~self.exits.get(target, 0):
                self.exits[target] = self.exits.get(target, 0) | live
                changed.add(target)

        moved = True
        while moved:
            moved = False
            for a, b, succ in reversed(graph):
                live = 0
                for n in succ:
                    live |= inputs.get(n, 0)
                for i in range(b-1, a-1, -1):
                    s = steps[i]
                    s.after = live
                    tail = s.target is not None and "XB_LOAD" not in s.text
                    if s.mn == "ret" and not s.gotos:
                        live = exit_live
                    elif s.target is not None:
                        if tail:
                            live |= exit_live
                        leave(s.target, live)
                        live |= self.uses.get(s.target, sum(FLAG.values()))
                    elif s.indirect:
                        if s.ends:
                            live |= exit_live
                        if live & ~self.any_exit:
                            self.any_exit |= live
                            wide = True
                        live |= self.any_use
                    live = (live & ~s.define) | s.use
                    s.before = live
                if live & ~inputs.get(a, 0) or a not in inputs:
                    inputs[a] = live | inputs.get(a, 0)
                    moved = True
        # A handler's body is entered through a switch at its start.
        for a, _, succ in graph:
            if a == 0 or steps[a].mn == "raw":
                self.uses[addr] |= inputs.get(a, 0)
        return changed, wide


FP_OP = w32_fsw.ARITH


def prune_fsw(steps):
    """Straight-line baseline for Wave B regression tests. PE is sticky:
    another arithmetic op kills C1 but cannot kill PE. A save, load from
    memory, fault, indirect observer or yield ends the proof. In particular
    FNCLEX alone preserves C1. Default to live at every exit."""
    pe, c1 = 1, 2
    live = pe | c1
    for s in reversed(steps):
        if s.flow or s.segments or s.mn == "raw":
            live = pe | c1
        elif s.mn == "fninit":
            live = 0
        elif s.mn == "fnclex":
            live &= ~pe
        elif FP_OP.search(s.text):
            if not live:
                s.text = FP_OP.sub(r"\1_dead(", s.text)
            live &= ~c1
            if EXIT.search(s.text):
                live = pe | c1
        elif s.mn in ("fchs", "fabs", "fxch"):
            live &= ~c1
        elif s.mn != "nop":
            live = pe | c1
        if s.labels:
            live = pe | c1
