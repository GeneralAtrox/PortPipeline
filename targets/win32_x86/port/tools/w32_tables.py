"""Emit bounded Win32 C units and typed import and function tables.
Nearest existing: xbp_shards.py - XBE batching does not split a single CFG.
"""
import hashlib
import json
import re

import w32_leaf
from w32_shards import Shards

from w32_fast import Function, partitions, fp_boundaries
from w32_flow import Program, fuse, instruction_lines, multiline_switch, parse

HEADER = '#include "w32.h"'
UNIT = 160


def checked_access(key, mnemonic, text):
    """Defer spilling the CPU only for a single, side-effect-free address.
    Keep segment faults before page checks, and leave compound accesses,
    changing stack pointers and mutable operands on the original path."""
    save = f"w_thread->fault_pc=0x{key}u; XB_SAVE(c); "
    accesses = re.findall(r"\b(?:rd|wr)(?:8|16|32)\(", text)
    if "xb_rmw" in text or "XB_RD64" in text:
        return save + text.removeprefix("XB_SAVE(c); ")
    if not accesses:
        return text
    slow = save + text.removeprefix("XB_SAVE(c); ")
    # Live immediate reads are conditional. Even a permission probe must
    # not turn an untaken arm into a fault (e.g. a split CMP immediate).
    if len(accesses) != 1 or "w_live(" in text or mnemonic not in {
            "mov", "movzx", "movsx", "add", "sub", "cmp", "and", "or", "xor", "test",
            "imul", "fld", "fild", "fadd", "fsub", "fmul", "fdiv", "fcom"}:
        return slow
    atom = r"(?:e(?:ax|bx|cx|dx|si|di|bp|sp)|0x[0-9a-f]+u)"
    access = re.search(rf"\b(rd|wr)(8|16|32)\(({atom}(?: \+ {atom})*)([,)])", text)
    if not access:
        return slow
    op, bits, addr, end = access.groups()
    write = int(op == "wr")
    if write and mnemonic != "mov" or end != ("," if write else ")"):
        return slow
    prefix, _, body = text.partition("{ XB_SAVE(c); xb_segment_fault(c); return; } ")
    if not body:
        prefix, body = "", text
    else:
        prefix += "{ " + save + "xb_segment_fault(c); return; } "
    args = f"{addr},{int(bits)//8}u,{write}"
    action = "put" if write else "get"
    body = body.replace(access[0], f"w_{action}{bits}(w_mem{end}", 1)
    return (prefix + f"{{ u8 *w_mem=w_direct({args}); if (!w_mem) {{ {save}w_mem=w_ptr({args}); }} "
            + body + " }")


def guarded(source, instructions, protected):
    """Leave clean instructions compiled on dirty pages. For an unprefixed
    MOV load with disp32 or CMP register,imm32 the last DWORD is pure data.
    Require the exact encoding and a single unambiguous lifted literal.
    """
    def guard(match):
        marker, key, text = match.groups()
        pc = int(key, 16)
        raw = instructions.get(pc, b"")
        size = len(raw)
        live = f"w_live(0x{key}u)"
        if size == 6:
            op, modrm = raw[:2]
            load = op in (0x8a, 0x8b) and (modrm & 0xc7 == 5 or
                                         modrm >> 6 == 2 and modrm & 7 != 4)
            compare = op == 0x81 and modrm & 0xf8 == 0xf8
            value = int.from_bytes(raw[2:], "little")
            literal = f"0x{value:x}u"
            if (load or compare) and text.count(literal) == 1:
                # Avoid constants synthesized for AL/AH masking or flags.
                operand = (rf"rd(?:8|32)\((?:\w+ \+ )?{literal}\)" if load else rf"b = {literal};")
                if re.search(operand, text):
                    size = 2
                    text = text.replace(literal, f"({live} ? rd32(0x{pc+2:x}u) : {literal})")
        if size:
            live += f" && w_diff(0x{key}u,{size}u)"
        # Capture instruction entry, including callees of a protected scope.
        # A failed checked access may transfer to an outer activation.
        if protected:
            text = checked_access(key, marker.split()[2], text)
        text = text.replace("wr32(p, (u32)t); wr32(p + 4u, (u32)(t >> 32));", "w32_w64(p, t);")
        return marker + f"if ({live}) {{ XB_SAVE(c); w_execute(c,0x{key}u); return; }} " + text

    return re.sub(r"(/\* ([0-9a-f]{8}) \w+ \*/ )(.*)", guard, source)


def local_returns(source, instructions):
    """A PUSH of a local label followed by JMP can act as a CALL. Keep
    both live instruction guards and require the callee's actual RET."""
    def resume(match):
        push, jump = (int(pc, 16) for pc in match.groups())
        raw = instructions.get(push, b"")
        if jump != push + 5 or len(raw) != 5 or raw[0] != 0x68:
            return match[0]
        pc = int.from_bytes(raw[1:], "little")
        label = f"L_{pc:08x}"
        if pc not in instructions or f"\n{label}:\n" not in source:
            return match[0]
        return (match[0].removesuffix("return;") +
                f"if (w_thread->ret != 0x{pc:x}u) return; XB_LOAD(c); XB_TICK(); goto {label};")

    return re.sub(r"/\* ([0-9a-f]{8}) push \*/ .*\n +/\* ([0-9a-f]{8}) jmp \*/ "
                  r"XB_SAVE\(c\); w_invoke\(c, 0x[0-9a-f]+u, w_thread->target\); return;", resume, source)


def units(addr, source, saves=(), instructions=None, protected=False, resume=None):
    """The precise form can resume at every registered fast exit."""
    source = instruction_lines(source)
    # Only CALL pushes a new return address. Propagate RET through tails
    # to the enclosing CALL, including split owners and shared epilogues.
    source = re.sub(r"xb_call\(c, (0x[0-9a-f]+u)\); return;",
                    r"w_invoke(c, \1, w_thread->target); return;", source)
    source = re.sub(r"xb_calli\(c, t, (0x[0-9a-f]+u)\); return;",
                    r"w_msvc_transfer(c, t); w_invoke(c, t, \1); return;", source)
    source = local_returns(source, instructions or {})
    # Preserve a checked live RET, including calls that tail through a thunk.
    source = source.replace("xb_bad_dispatch(c); return;", 'w_fail("unproved switch",w_thread->target);')
    source = re.sub(r"(esp \+= \d+u; goto xb_out;)", r"w_ret(esp); \1", source)
    source = source.replace('#include "xb_rt.h"', HEADER)
    for flag in ("irq_disabled", "eflags_id"):
        source = source.replace("c->" + flag, "w_thread->" + flag)
    # A callee, another fiber, or an earlier instruction may have written
    # this instruction. Resume from its exact VA with the live locals.
    name = f"{addr:08x}"
    owner = f"xb_seh_owner_{name}"
    if owner in source:
        call = f"xb_seh_body_{name}(c, 0x{name}u);"
        if source.count(call) != 1:
            raise ValueError("unexpected handler3 entry " + name)
        source = source.replace(call, f"w_seh_enter(c, &{owner});")
        protected = True
    source = guarded(source, instructions or {}, protected)
    lines = source.splitlines()
    landing = re.compile(r"xb_call\(c, 0x([0-9a-f]+)u\); XB_LOAD")
    bound = any(int(m[1], 16) in saves for m in landing.finditer(source))
    if len(lines) <= 398 and not bound and resume is None:
        yield lines
        return
    # The core emits one scoped statement per instruction. Split only between
    # instructions, with labels attached. Each edge saves all GPRs and flags.
    start = lines.index("    XB_ENTER(c);") + 1
    # Exception owners have multiple legal entry VAs. Keep the descriptor
    # and entry validation in the dispatcher, outside instruction fragments.
    handler = next((f"xb_{kind}_body_{name}" for kind in ("seh", "cxx")
                    if f"xb_{kind}_owner_{name}" in source), None)
    dispatch = []
    saved = False
    if handler:
        switch = lines.index("    switch (entry) {", start)
        saved = switch != start
        if saved and lines[start:switch] != ["    u32 xb_part_sp = esp, xb_part_pc = rd32(esp);"]:
            raise ValueError("unrecognized owner locals " + name)
        stop = lines.index("    }", switch)
        dispatch = lines[switch:stop+1]
        preamble = [line.replace("static void "+handler, "void "+handler) for line in lines[:start-1]]
        start = stop+1
    end = lines.index("xb_out:") if "xb_out:" in lines else len(lines) - 1
    body, labels = [], {}
    for line in lines[start:end]:
        if line.startswith("L_"):
            labels[line[:-1]] = len(body)
        else:
            match = landing.search(line)
            if match and int(match[1], 16) in saves:
                msvc = isinstance(saves, dict) and saves[int(match[1], 16)] == "msvc"
                bind = "w_bind_msvc" if msvc else "w_bind_jump"
                line = line.replace("xb_call(", "%s(c,%du); xb_call(" % (bind, len(body)+2))
                labels["resume_%d" % len(body)] = len(body)+1
            body.append(line)
    name = "xb_%s_%08x" % ("fn" if resume is None else "slow", addr)
    # No internal edges or host landings: enter the requested instruction
    # directly. No fragment number, spill/reload loop or second C function.
    if (resume and not handler and not bound and not labels and max(resume) <= len(body) <= UNIT
            and body[-1].endswith("goto xb_out;")):
        cases = [f"    case {n}u: goto step_{n};" for n in sorted(resume)]
        code = [(f"step_{n}: " if n in resume else "") + line.replace("goto xb_out;", "{ XB_SAVE(c); return; }")
                for n, line in enumerate(body, 1)]
        yield [*(line for line in lines[:start] if line.startswith("#")),
               f"void {name}(XbCpu *c, u32 pc)", "{", "    XB_ENTER(c);", "    switch (pc) {",
               *cases, '    default: w_fail("invalid block",pc);', "    }", *code, "}"]
        return
    decls, cases = [], []
    for i in range(0, len(body), UNIT):
        part = name + "_p%d" % (i // UNIT)
        chunk = body[i:i+UNIT]
        guard = saved and any("xb_part_sp" in line for line in chunk)
        args = ", u32 xb_part_sp, u32 xb_part_pc" if guard else ""
        values = ", xb_part_sp, xb_part_pc" if guard else ""
        proto = f"u32 {part}(XbCpu *c, u32 pc{args})"
        decls.append(proto + ";")
        cases.append(f"case {i // UNIT}u: pc = {part}(c, pc{values}); break;")
        includes = [s for s in lines[:start] if s.startswith("#")]
        if handler and any(handler in line for line in chunk):
            includes.append(f"void {handler}(XbCpu *, u32);")
        block = includes + [
            proto, "{", "    XB_ENTER(c);", "    switch (pc) {"]
        entries = {i} | {n for n in [*labels.values(), *(n-1 for n in resume or ())] if i <= n < i + UNIT}
        block.extend("    case %du: goto step_%d;" % (n+1, n) for n in sorted(entries))
        block += ['    default: w_fail("invalid block",pc);', "    }"]

        def edge(m):
            return "{ XB_SAVE(c); return %du; }" % (labels[m[1]]+1)
        for n, line in enumerate(chunk, i):
            line = line.replace("return;", "return 0;").replace("goto xb_out;", "{ XB_SAVE(c); return 0; }")
            line = re.sub(r"goto (L_[0-9a-f]+);", edge, line)
            block.append(("step_%d: " % n if n in entries else "") + line)
        last = body[min(i+UNIT, len(body))-1]
        terminal = (last.endswith("goto xb_out;") or " jmp */" in last or
                    "falls into the next function" in last or last.endswith("return;") or
                    re.search(r" (?:ret|int3|hlt) \*/", last) or last.startswith("    goto L_"))
        if not terminal:
            block.append("    XB_SAVE(c); return %du;" % (i+UNIT+1 if i+UNIT < len(body) else 0))
        block.append("}")
        yield block
    enter = ["    WScope scope;", "    w_scope_begin(&scope);",
             "    if (setjmp(scope.host)) pc = w_landing();"] if bound else []
    leave = ["    w_scope_end(&scope);"] if bound else []
    if handler:
        def dispatch_entry(m):
            return f"pc = {labels[m[1]]+1}u; break;"
        dispatch = [re.sub(r"goto (L_[0-9a-f]+);", dispatch_entry, line) for line in dispatch]
        setup = [*preamble, "    u32 pc;"]
        if saved:
            setup.append("    u32 xb_part_sp = c->esp, xb_part_pc = rd32(c->esp);")
        setup.extend(dispatch)
        if resume is not None:
            # Keep the typed descriptor and every alternative entry on the
            # precise dispatcher. Ordinary calls enter the /O2 definition.
            setup = [line for line in setup if not line.startswith(f"void xb_fn_{addr:08x}(")]
            setup.insert(0, f"void {name}(XbCpu *, u32);")
            setup += [f"    {name}(c, pc);", "}", f"void {name}(XbCpu *c, u32 pc)", "{"]
    elif resume is not None:
        setup = ["void %s(XbCpu *c, u32 pc);" % name, "void %s(XbCpu *c, u32 pc)" % name, "{"]
    else:
        setup = ["void %s(XbCpu *c)" % name, "{", "    u32 pc = 1;"]
    # Very large initializers may have hundreds of fragments. Route through
    # bounded sub-switches, keeping setjmp and the return loop in the owner.
    divisor = UNIT
    if len(decls)*2+len(setup)+len(enter)+len(leave)+5 > 400:
        width = 128
        divisor *= width
        prototypes, groups = [], []
        for i in range(0, len(decls), width):
            part = f"{name}_group{i//width}"
            args = ", u32 xb_part_sp, u32 xb_part_pc" if saved else ""
            values = ", xb_part_sp, xb_part_pc" if saved else ""
            proto = f"u32 {part}(XbCpu *c, u32 pc{args})"
            prototypes.append(proto+";")
            groups.append(f"case {i//width}u: pc = {part}(c, pc{values}); break;")
            unused = ["    (void)xb_part_sp; (void)xb_part_pc;"] if saved else []
            yield [HEADER, *decls[i:i+width], proto, "{", *unused,
                   f"    switch ((pc - 1u) / {UNIT}u) {{", *cases[i:i+width],
                   '    default: w_fail("invalid subfragment",pc);', "    }", "    return pc;", "}"]
        decls, cases = prototypes, groups
    yield [HEADER, *decls, *setup, *enter,
           "    while (pc) { switch ((pc - 1u) / %du) {" % divisor, *cases,
           '    default: w_fail("invalid fragment",pc);', "    } }", *leave, "}"]


class Writer(Shards):
    def __init__(self, directory, saves=(), *, protected=False):
        self.protected = protected
        self.saves = saves
        super().__init__(directory)
        self.guarded = set()
        self.setters = {}
        self.program = None

    def precise_only(self, addr, source, instructions):
        """Bodies that own a host landing or resume at a pushed label."""
        if not instructions or multiline_switch(source):
            return True
        landing = {int(a, 16) for a in re.findall(r"xb_call\(c, 0x([0-9a-f]+)u\)", source)}
        call = re.sub(r"xb_call\(c, (0x[0-9a-f]+u)\); return;",
                      r"w_invoke(c, \1, w_thread->target); return;", source)
        return (addr in self.setters or landing & set(self.saves) or
                f"xb_seh_owner_{addr:08x}" in source or "xb_part_sp" in source or
                (f"xb_cxx_owner_{addr:08x}" in source and
                 self.program.functions[addr][0].addr != addr) or
                source.count("XB_ENTER(c);") != 1 or local_returns(call, instructions) != call)

    def analyse(self, results, image=None):
        """Solve whole-program register facts before emitting fast code."""
        self.program = Program()
        self.program.opaque.update(self.saves)
        self.program.checked = self.setters.keys()
        for addr, result in results.items() if isinstance(results, dict) else results:
            self.inspect(self.program, addr, result, self.saves)
        self.solve(image)

    @staticmethod
    def inspect(program, addr, result, saves):
        steps = parse(result)
        program.inspect(addr, steps, result.c, saves, w32_leaf.candidate)
        if "const XbCxxOwner xb_cxx_owner_" in result.c:
            # Caller flags and precise catch entries may be inspected by
            # the unwinder, including across a non-returning throw.
            for step in steps:
                step.use |= 2261
            program.add(addr, steps)
            program.exits[addr] = 2261
        else:
            program.add(addr, steps, [n for chunk in partitions(steps) for n in fuse(chunk)])

    def solve(self, image):
        if image is not None:
            # Scan unaligned little-endian pointers once, rather than searching
            # the entire image again for each of tens of thousands of roots.
            view = memoryview(image)
            self.program.taken = set()
            for offset in range(4):
                end = len(view) - (len(view)-offset) % 4
                self.program.taken.update(a for a in view[offset:end].cast("I") if a in self.program.functions)
        self.program.solve()

    def add(self, addr, source, instructions=None):
        if instructions and addr in instructions:
            self.guarded.add(addr)
        resume = None
        if self.program and addr in self.program.functions and not self.precise_only(addr, source, instructions):
            fast = Function(addr, self.program, instructions)
            if "const XbCxxOwner xb_cxx_owner_" in source:
                fast.normal_entry()
                fast.entries.update(fast.where[label] for label in re.findall(r"case 0x\w+: goto (L_\w+);", source))
            headers = [h for h in source.splitlines() if h.startswith("#include") and h != '#include "xb_rt.h"']
            if addr in self.guarded and addr not in self.program.opaque and any(s.mn == "ret" for s in self.program.functions[addr]):
                self.program.cacheable.add(addr)
                single = w32_leaf.single_return(addr, source, instructions)
                if single:
                    self.append("fast", self.fast, single)
                    return
            for lines in fast.parts(headers):
                self.append("fast", self.fast, lines)
            resume = fast.entries
        for unit in units(addr, source, self.saves, instructions, self.protected, resume):
            self.append("slow" if self.program else "guest", self.pending, fp_boundaries(unit))
        if self.program and resume is None:
            self.append("adapters", self.adapters, w32_leaf.precise_adapter(addr))

    def tables(self, ws, emitted, exe, imports=None, image_sha=None):
        self.flush()
        self.flush_fast()
        info = ws.info
        header = [HEADER]
        for prefix, ctype, rows, size in [
            ("entries", "XbEntry", emitted, 190),
            ("imports", "WImport", info["imports"] if imports is None else imports, 380),
        ]:
            groups = []
            for i in range(0, len(rows), size):
                data = rows[i:i+size]
                key = "%s_%d" % (prefix, i//size)
                header.append("extern const %s %s[];" % (ctype, key))
                groups.append(key)
                block = [HEADER]
                if prefix == "entries":
                    values = []
                    for a in data:
                        fn = f"xb_fn_{a:08x}"
                        decl = f"void {fn}(XbCpu *);"
                        if a not in self.guarded:
                            # An externally supplied fixture has no decoded
                            # instruction guards. Retain whole-page fallback.
                            decl += (f" static void entry_{a:x}(XbCpu *c) {{ if (w_live(0x{a:x}u))"
                                     f" w_execute(c,0x{a:x}u); else {fn}(c); }}")
                            fn = f"entry_{a:x}"
                        block.append(decl)
                        values.append(f"    {{0x{a:x}u, {fn}}},")
                    w32_leaf.fast_rows(self.program, data, key, block)
                else:
                    values = ["    {0x%xu, %s, %s, 0x%xu, 0x%xu}," % (r["slot"], json.dumps(r["dll"]),
                              json.dumps(r["name"] or "#%d" % r["ordinal"]), r.get("hmod", 0), r.get("data_va", 0)) for r in data]
                self.write(key + ".c", block + ["const %s %s[] = {" % (ctype, key), *values, "};"])
            if prefix == "entries":
                w32_leaf.fast_index(groups, size, header)
            header += ["static const %s *const %s[] = {%s};" % (ctype, prefix, ", ".join(groups) or "0"),
                       "const u32 w_%s_count = %du;" % (prefix, len(rows)),
                       "const %s *w_%s(u32 i) { return i < %du ? &%s[i/%du][i%%%du] : NULL; }" %
                       (ctype, prefix, len(rows), prefix, size, size)]
        header += ["const char w_exe[] = %s;" % json.dumps(exe.name),
                   "const char w_sha[] = \"%s\";" % info["exe_sha256"],
                   "const char w_loaded_sha[] = \"%s\";" % (image_sha or hashlib.sha256(ws.buf).hexdigest()),
                   "const u32 w_entry = 0x%xu, w_base = 0x%xu, w_size = 0x%xu;" %
                   (info["entry"], ws.base, len(ws.buf))]
        header += ["u32 w_setter_size(u32 addr)", "{", "    (void)addr;"]
        for addr, size in self.setters.items():
            header.append(f"    if (addr==0x{addr:x}u) return {size}u;")
        self.write("import_names.c", header + ["    return 0;", "}"])
