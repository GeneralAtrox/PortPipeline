"""Emit the fast form of a generated function (runtime/core/w32_fast.h).
Nearest existing: w32_tables.units guards every instruction for changed code,
faults and selectors. That form stays as xb_slow_ADDR(c, pc), and every check
that fails here continues in it at the same instruction.
"""
import re

import w32_leaf as abi
import w32_fsw
from w32_spin import spins
from w32_access import Coverage, accesses, analyse
from w32_double import HEADER as DOUBLE, runs
from w32_flow import BITS, FLAG, STATE, WRITTEN

HEADER = '#include "w32_fast.h"'
X87 = '#include "../../x86_core/runtime/xb_x87_chop.h"'
ASSIGN = re.compile(r"\b(cf|pf|af|zf|sf|of) = [^;]+;")
NAME = re.compile(r"\b(%s)\b" % "|".join(STATE))
XMM = re.compile(r"c->xmm\[([0-7])\]")
STRING = re.compile(r"\{ u32 d = df \? 0u - (\d)u : \du; while \(ecx\) \{ (.*) \} \}")


def fp_boundaries(lines):
    """Precise entries can also be reached directly via EH, setjmp or the
    mutable-code path. Establish host controls before any floating point."""
    body = "\n".join(lines)
    if "XB_ENTER(c);" not in body or not re.search(r"\bxb_f(?!n_)|c->xmm\[", body):
        return lines
    body = body.replace("XB_ENTER(c);", "XB_ENTER(c); xb_host_fp();")
    body = body.replace("XB_LOAD(c);", "XB_LOAD(c); xb_host_fp();")
    return [X87, *body.splitlines()]


def simplify(text, live):
    """Drop flag results nobody reads, then values only they used."""
    text = re.sub(r"\bcf = of = ([^;]+);", r"cf = \1; of = \1;", text)
    text = ASSIGN.sub(lambda m: m[0] if live & FLAG[m[1]] else "", text)
    text = re.sub(r"if \(n == 1u\) \{ +\}", "", text)
    while True:
        def prune(m):
            keep = []
            # A comma inside a helper call separates arguments, not locals.
            # Only split before another initialized scalar declarator.
            for part in re.split(r", (?=[a-zA-Z_]\w* = )", m[2]):
                name = part.split(" = ")[0]
                if len(re.findall(r"\b%s\b" % name, text)) > 1:
                    keep.append(part)
            return f"{m[1]} {', '.join(keep)};" if keep else ""
        new = re.sub(r"\b(u32|u64|s64) ([abrtx] = [^;]*);", prune, text)
        new = re.sub(r" {2,}", " ", new)
        if new == text:
            return ";" if re.fullmatch(r"\{ *\}", text) else text
        text = new


def shape(s):
    """The statement with its accesses first and in one spelling."""
    text = re.sub(r"^XB_SAVE\(c\); (?=\{)", "", s.text)
    text = text.replace("wr32(p, (u32)t); wr32(p + 4u, (u32)(t >> 32));", "W_WR64(p, t);")
    text = text.replace("XB_RD64(", "W_RD64(")
    m = re.match(r"\{ u32 p = ([^;]+); (.*) \}(.*)$", text)
    if m and re.search(r"W_(?:RD|WR)64\(p[,)]", m[2]):
        text = "{ " + re.sub(r"\bp\b", m[1], m[2]) + " }" + m[3]
        text = re.sub(r"^\{ (xb_\w+\([^{}]*\);) \}", r"\1", text)
    if s.mn == "push":
        text = re.sub(r"^\{ u32 t = (.*); esp -= 4u; wr32\(esp, t\); \}$",
                      r"{ u32 t = \1; wr32(esp - 4u, t); esp -= 4u; }", text)
        text = re.sub(r"^\{ u32 t = (\w+); wr32\(esp - 4u, t\); esp -= 4u; \}$",
                      r"wr32(esp - 4u, \1); esp -= 4u;", text)
    if s.mn == "pop":
        text = re.sub(r"^\{ u32 t = rd32\(esp\); esp \+= 4u; (e[a-ds][xi]|ebp) = t; \}$",
                      r"\1 = rd32(esp); esp += 4u;", text)
    if s.mn == "leave":
        text = text.replace("esp = ebp; ebp = rd32(esp); esp += 4u;", "esp = ebp + 4u; ebp = rd32(ebp);")
    if s.mn == "ret":
        text = re.sub(r"^(esp \+= \d+u; goto xb_out;)$", r"w_thread->ret = rd32(esp); \1", text)
    text = re.sub(r"xb_calli\(c, t, (0x[0-9a-f]+u)\); return;",
                  r"w_msvc_transfer(c, t); w_invoke(c, t, \1); return;", text)
    return text


def partitions(steps):
    """Keep flags fused only within a part. Prefer natural block boundaries,
    cutting long straight-line initializers between scoped statements."""
    start = 0
    while len(steps)-start > 300:
        end = next((i for i in range(start+300, start+199, -1)
                    if steps[i].labels or steps[i-1].flow), start+300)
        yield steps[start:end]
        start = end
    yield steps[start:]


class Function:
    """Compose one fast function from the solved steps of w32_flow.Program."""

    def __init__(self, addr, program, instructions=None):
        self.addr, self.program = addr, program
        self.steps = steps = program.functions[addr]
        self.spins = spins(steps, instructions or {})
        self.entries, self.calls = set(), {}
        sizes = [s.addr+s.size for s in steps if s.addr is not None]
        first = min(s.addr for s in steps if s.addr is not None)
        self.segments = 0
        for s in steps:
            self.segments |= s.segments
        self.stale = "W_PRECISE(%du,0x%xu,0x%xu)" % (self.segments, first, max(sizes)-1)
        self.where = {label: s.at for s in steps for label in s.labels}

    def bail(self, at):
        self.entries.add(at)
        return "W_BAIL(%du)" % at

    def edge(self, s, text):
        """Test the budget before switching fibers. PARK is conditional and
        must not kill dirty facts on the common, non-yielding path."""
        if "XB_TICK();" not in text:
            return text
        switch = re.search(r"XB_TICK\(\); (switch \(t\) \{[^{}]*\})", text)
        if switch:
            cold = re.sub(r"goto (L_[0-9a-f]{8});", lambda m: self.bail(self.where[m[1]]), switch[1])
            cold = re.sub(r"default: .*$", "default: break; }", cold)
        else:
            cold = self.bail(self.where[s.gotos[0]])
        tick = "if (W_TICK()) w_tick(c,esp); else w_yield();" if s.at in self.spins else "w_tick(c,esp);"
        cond = "" if s.at in self.spins else "if (W_TICK()) "
        return text.replace("XB_TICK();", cond + "{ @PARK@ " + tick + f" @RESUME@ if ({self.stale}) {cold} }}")

    def string(self, s, text):
        """REP MOVS and STOS as a whole when the pages allow it."""
        m = STRING.search(text)
        if not m or s.mn not in ("movs", "stos"):
            return text
        size = int(m[1])
        value = re.search(r"wr\d+\(edi, (.*)\); (?:esi|edi) \+= d", m[2])[1]
        name = "w_movs(edi, esi, ecx" if s.mn == "movs" else f"w_stos(edi, {value}, ecx"
        step = " esi += ecx * %du;" % size if s.mn == "movs" else ""
        return (f"if (ecx && {name}, {size}u, df)) {{{step} edi += ecx * {size}u; ecx = 0; }} else "
                + text)

    def statement(self, s, coverage, i):
        """One guest instruction with the checks it needs."""
        text = shape(s)
        found = accesses(text)
        memory = re.search(r"\b(?:rd|wr|W_RD|W_WR)\d+\(", text)
        plain = found is not None and "while (" not in text and not re.search(
            r"xb_(?:fnsave|frstor|fnstenv|fldenv|set_sel|selector|cpuid|port|trap|locked|cx|rmw)|c->(?:irq|eflags)", text)
        if plain:
            text = simplify(text, s.after) if (s.define and s.mn != "fcomi") or s.mn in ("shl", "shr", "sar") else text
            checks = coverage.checks(i)
            if s.target is not None or s.indirect or "xb_import(" in text:
                text = abi.call(self, s, text)
            text = self.edge(s, re.sub(r"\b(rd|wr)(8|16|32)\(", lambda m: "W_" + m[0].upper(), text))
            if checks:
                failed = " || ".join("!" + c for c in checks)
                text = f"if (W_INVALID({failed})) {self.bail(s.at)} " + text
        else:
            text = s.text.replace("wr32(p, (u32)t); wr32(p + 4u, (u32)(t >> 32));", "w32_w64(p, t);")
            text = re.sub(r"xb_call\(c, (0x[0-9a-f]+u)\); return;", r"w_invoke(c, \1, w_thread->target); return;", text)
            text = re.sub(r"xb_calli\(c, t, (0x[0-9a-f]+u)\); return;",
                          r"w_msvc_transfer(c, t); w_invoke(c, t, \1); return;", text)
            text = self.string(s, self.edge(s, text))
            text = f"w_thread->fault_pc = 0x{s.addr:x}u; XB_SAVE(c); " + text
            for flag in ("irq_disabled", "eflags_id"):
                text = text.replace("c->" + flag, "w_thread->" + flag)
            if not s.ends and (memory or "xb_" in text):
                text += f" if ({self.stale}) {self.bail(s.at+1)}"
        text = text.replace("XB_SAVE(c);", f"@SAVE{s.at}:2261@").replace("XB_LOAD(c);", "@LOAD2261@")
        text = text.replace("xb_bad_dispatch(c); return;", 'w_fail("unproved switch",w_thread->target);')
        return w32_fsw.emit(self, s, text)

    def runs(self):
        """Statements between labels, calls and anything not plain."""
        run = []
        for s in self.steps:
            if s.labels and run:
                yield run
                run = []
            run.append(s)
            text = shape(s)
            if s.ends or s.target is not None or s.indirect or "XB_LOAD" in text or accesses(text) is None or "while (" in text:
                yield run
                run = []
        if run:
            yield run

    def dirty(self, texts):
        """Registers that may differ from the CPU before each statement."""
        before, entry = {}, {0: frozenset(abi.ARGS)}
        graph = list(self.program.blocks(self.steps))
        work = [0]
        ranges = {a: (b, succ) for a, b, succ in graph}
        while work:
            a = work.pop()
            b, succ = ranges[a]
            now = entry[a]
            for i in range(a, b):
                before[i] = before.get(i, frozenset()) | now
                changed = {m[1] for m in WRITTEN.finditer(texts[i])}
                now = now | changed
                if "@LOAD" in texts[i]:
                    target = self.calls.get(self.steps[i].at)
                    if self.program.gpr_mod.get(target, 255) == 255:
                        now = abi.PAIR if self.steps[i].at in self.calls else frozenset()
            for n in succ:
                if n not in entry or not now <= entry[n]:
                    entry[n] = entry.get(n, frozenset()) | now
                    work.append(n)
        return before

    def normal_entry(self):
        # EH funclets and catch continuations enter the precise dispatcher.
        blocks = {a: (b, succ) for a, b, succ in self.program.blocks(self.steps)}
        pending, reached = [0], set()
        while pending:
            a = pending.pop()
            if a not in reached:
                reached.add(a)
                pending.extend(blocks[a][1])
        self.steps = [s for a in sorted(reached) for s in self.steps[a:blocks[a][0]]]

    def parts(self, headers):
        steps = self.steps
        chunks = list(partitions(steps))
        self.part = {s.at: i for i, chunk in enumerate(chunks) for s in chunk}
        self.split = len(chunks) > 1
        incoming = {self.where[g] for s in steps for g in s.gotos if self.part[s.at] != self.part[self.where[g]]}
        for i, chunk in enumerate(chunks):
            self.steps = chunk
            entries = {s.at for s in chunk if s.at in incoming}
            if not i or not chunks[i-1][-1].ends:
                entries.add(chunk[0].at)
            lines = self.lines(i, entries)
            lines[1:1] = headers
            yield lines

    def lines(self, part, entries):
        texts = []
        for run in self.runs():
            coverage = Coverage(analyse([shape(s) for s in run]))
            texts += [self.statement(s, coverage, i) for i, s in enumerate(run)]
        dirty = {} if self.split else self.dirty(texts)
        body = " ".join(re.sub(r"@(?:SAVE|LOAD)[0-9:]+@", "", t) for t in texts)
        xmm = sorted(set(XMM.findall(body)))
        fp = bool(xmm or re.search(r"\bxb_f(?!n_|_[0-9a-f])", body))
        dirty_xmm = set()
        if xmm:
            # Generated lane stores and helper destinations. Treat unknown
            # pointer-taking helpers as writers, including packed memcpy.
            for m in XMM.finditer(body):
                suffix = body[m.end():m.end()+20]
                if suffix.startswith("["):
                    if re.match(r"\[\d+\]\s*(?:[-+*/|^&]?=(?!=)|[-+]{2})", suffix):
                        dirty_xmm.add(m[1])
                else:
                    dirty_xmm.add(m[1])
            texts = [XMM.sub(r"xmm\1.lane", text) for text in texts]
        # A comparison may need only one of the operands kept for it.
        names = sorted(set(re.findall(r"\bf[ab](\d+)\b", body)))
        for n in names:
            for name in ("fa"+n, "fb"+n):
                if len(re.findall(rf"\b{name}\b", body)) == 1:
                    texts = [re.sub(rf"\b{name} = \w+; ", "", t) for t in texts]
                    body = re.sub(rf"\b{name} = \w+; ", "", body)
        doubles = runs(self.steps, texts, self.bail)
        used = {m[1] for m in NAME.finditer(body)} | ({"esp"} if "W_TICK()" in body else set())
        last = self.steps[-1]
        leaves = "goto xb_out;" in body
        if not self.split:
            used |= abi.ARGS
            if leaves or not last.ends:
                used.add("eax")
        exits = self.program.exits.get(self.addr, 0) | self.program.any_exit

        def save(regs, live=0):
            names = [r for r in STATE if r in used and (r in regs and r not in FLAG or live & FLAG.get(r, 0))]
            return " ".join([*(f"c->{r} = {r};" for r in names),
                             *(f"_mm_storeu_si128((__m128i *)c->xmm[{j}],xmm{j}.bits);" for j in xmm if j in dirty_xmm)])

        def fill(i, text):
            at = self.steps[i].at
            regs, reloads = set(BITS), set(BITS)
            if at in self.calls:
                target = self.calls[at]
                incoming = self.program.gpr_in.get(target, 255)
                modified = self.program.gpr_mod.get(target, 255)
                # EAX must reach the pair even on a path that preserves it.
                regs = {r for r in regs if incoming & BITS[r] or r == "eax"} - abi.ARGS
                reloads = {r for r in reloads if modified & BITS[r]} - abi.PAIR
            prefix = text.partition("@SAVE")[0] if at in self.calls else text
            changed = written if self.split else {m[1] for m in WRITTEN.finditer(prefix)}
            if "@PARK@" in text:
                text = text.replace("@PARK@", save(written, sum(FLAG.values())))
                text = text.replace("@RESUME@", "@LOAD2261@")
            spill = (dirty.get(i, set()) | changed) - (BITS.keys()-regs)
            text = re.sub(r"@SAVE\d+:(\d+)@", lambda m: save(spill, int(m[1])), text)

            def reload(m):
                loads = [f"{r} = c->{r};" for r in STATE if r in used and
                         (r not in BITS or r in reloads) and (r not in FLAG or int(m[1]) & FLAG[r])]
                loads += [f"xmm{j}.bits = _mm_loadu_si128((const __m128i *)c->xmm[{j}]);" for j in xmm]
                return " ".join((["xb_host_fp();"] if fp else []) + loads)
            return re.sub(r"@LOAD(\d+)@", reload, text)

        written = {m[1] for m in WRITTEN.finditer(body)}
        if not self.split:
            written |= abi.ARGS
        out = [HEADER]
        if fp:
            out.append(X87)
        if doubles:
            out.append(DOUBLE)
        proto_line = len(out)
        out += [f"void xb_slow_{self.addr:08x}(XbCpu *c, u32 pc);"]
        out += abi.declarations(texts)
        self.entries.add(1)
        name = f"xb_fn_{self.addr:08x}"
        if not part:
            out += abi.entry(self.addr, self.stale, self.split)
        if self.split:
            out += [f"u32 {name}_fast{part}(XbCpu *c, u32 entry)", "{"]
        if fp:
            out.append("    xb_host_fp();")
        if xmm:
            out.append("    union { __m128i bits; u32 lane[4]; } " + ", ".join(f"xmm{j}" for j in xmm) + ";")
            out += [f"    xmm{j}.bits = _mm_loadu_si128((const __m128i *)c->xmm[{j}]);" for j in xmm]
        if re.search(r"\bW_(RD|WR)\d+\(", body):
            out.append("    u8 *const ram = w_ram;")
        locals_ = used if self.split else used - abi.ARGS
        if locals_:
            out.append("    u32 " + ", ".join(f"{r} = c->{r}" for r in STATE if r in locals_) + ";")
        kept = [f"{p}{n} = 0" for n in names for p in ("fa", "fb") if re.search(rf"\b{p}{n}\b", body)]
        out += ["    u32 " + ", ".join(kept[i:i+12]) + ";" for i in range(0, len(kept), 12)]
        jumps = set(re.findall(r"goto (L_[0-9a-f]{8});", body))
        bails = any("W_BAIL(" in text for text in texts)
        if bails:
            out.append("    u32 pc;")

        continuations = set()

        def chain(at):
            fn = f"{name}_fast{self.part[at]}"
            continuations.add(fn)
            return f"{{ {save(written, sum(FLAG.values()))} W_TAIL {fn}(c,{at}u); }}"

        if self.split:
            cases = [f"case {at}u: goto IN_{at};" for at in sorted(entries)]
            out += ["    switch (entry) {", *["    "+" ".join(cases[i:i+12]) for i in range(0, len(cases), 12)],
                    '    default: w_fail("invalid continuation",entry);', "    }"]
            jumps = {g for g in jumps if self.part[self.where[g]] == part}
        tail = []
        if self.split and not last.ends and last.at+1 in self.part:
            tail.append("    "+chain(last.at+1))
        if leaves or not last.ends and not tail:
            if leaves:
                tail.append("xb_out:")
            output = written if self.split else written - abi.PAIR
            if not self.split and self.program.gpr_mod[self.addr] != 255:
                output -= {r for r in abi.ARGS if not self.program.gpr_mod[self.addr] & BITS[r]}
            tail += ["    " + save(output, exits), "    return;" if self.split else "    return ((u64)esp<<32)|eax;"]
        if bails:
            tail += ["bail:", "    " + save(written, sum(FLAG.values())), f"    xb_slow_{self.addr:08x}(c, pc);"]
            if not self.split:
                tail.append("    return w_result(c);")
        tail.append("}")
        room = max(1, 390-len(out)-len(tail))
        joined = max(1, -(-len(texts)//max(1, room-room//4)))
        split = not self.split and len(jumps)+len(texts) < room
        line = []
        for i, (s, text) in enumerate(zip(self.steps, texts)):
            labels = [label for label in s.labels if label in jumps]
            if self.split and s.at in entries:
                labels.append(f"IN_{s.at}")
            if (labels and split or len(line) >= joined) and line:
                out.append("    " + " ".join(line))
                line = []
            if split:
                out += [label + ":" for label in labels]
            else:
                line += [label + ":" for label in labels]
            text = fill(i, text)
            if self.split:
                text = re.sub(r"goto (L_[0-9a-f]{8});", lambda m:
                              m[0] if m[1] in jumps else chain(self.where[m[1]]), text)
                text = text.replace("return;", "return 0;")
            else:
                text = text.replace("return;", "return w_result(c);")
            if text != ";":
                line.append(text)
            elif labels:
                line.append(";")
        if line:
            out.append("    " + " ".join(line))
        if self.split:
            out[proto_line] += "".join(f" u32 {fn}(XbCpu *, u32);" for fn in sorted(continuations))
            tail = [t.replace("return;", "return 0;") for t in tail]
            if bails:
                tail.insert(-1, "    return 0;")
        out += tail
        return out
