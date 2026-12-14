"""Port-only SH-2 flow for software interrupts and computed local branches.

Nearest existing: FunctionTranslator.resolve_table handles single-block loads.
These dispatchers pass the next pointer between blocks, sometimes via the stack.
"""
from collections import defaultdict
from dataclasses import replace

from .translate import FunctionTranslator, Image, TranslateError, writes


class PortImage(Image):
    """Distinguish a trap with a port continuation during CFG traversal only."""

    def insn(self, a):
        i = super().insn(a)
        return replace(i, op="port_trapa") if i.op == "trapa" else i


class PortFlow(FunctionTranslator):
    live_slots = frozenset()
    promoted = False
    shared = frozenset()
    needs_context = False

    def local(self, a):
        # Some compilers put the literal pool directly after a non-returning
        # call. Keep the call and a real escape for an unexpected return.
        if (self.call_sites and a != self.entry and a - 4 in self.insns
                and self.insns[a - 4].op in ("jsr", "bsr", "bsrf")
                and self.img.has(a, 2) and self.img.insn(a).op == "illegal"
                and any(i.op in ("mov.w@pc", "mov.l@pc") and i.ea == a for i in self.insns.values())):
            self.entries.add(a)
        return super().local(a)

    def _traverse(self, decided):
        if not self.call_sites:
            return super()._traverse(decided)
        image = self.img
        self.extra = {}
        self.img = PortImage(image.data, image.base)
        try:
            super()._traverse(decided)
        finally:
            self.img = image
        for a, i in self.insns.items():
            if i.op == "port_trapa":
                if a in self.slots:
                    raise TranslateError(f"slot-illegal instruction at {a:08x}: trapa")
                self.insns[a] = image.insn(a)
        shared = [a for a in self.dec_used if self.insns[a].op == "jmp" and
                  (self.pr_targets or self.slot_source(a))]
        self.shared = set(shared)
        self.needs_context = bool(shared) or any(i.op == "trapa" for i in self.insns.values())
        if shared:
            flow = JumpValues(self)
            for pc in shared:
                if super()._decide(pc) is not None:
                    continue
                targets = flow.values(pc, self.insns[pc].m)
                if targets and all(not v % 2 and self.local(v) for v in targets):
                    self.extra[pc] = ("table", tuple(sorted(targets)))

    def slot_source(self, pc):
        return any(self.insns[a].op == "mov.l@pc" and self.insns[a].ea in self.live_slots
                   for a in range(self.block_start(pc), pc, 2))

    def _decide(self, a):
        return getattr(self, "extra", {}).get(a) or super()._decide(a)

    @staticmethod
    def on_bus(i):
        return i.op == "trapa" or FunctionTranslator.on_bus(i)

    @staticmethod
    def status():
        return "((sh4_stc_sr() & 0xfffffcfcu) | (sm << 9) | (sq << 8) | (ss << 1) | t)"

    def resume(self, pc):
        regs = [f"r{n}" for n in range(16)]
        self.use(*regs, "pr", "mach", "macl", "t", "ss", "sm", "sq")
        return f"SAT_RESUME_SH2({pc}, {self.status()}, pr, mach, macl, {', '.join(regs)});"

    def emit_insn(self, i, consts):
        if i.op != "trapa":
            return super().emit_insn(i, consts)
        # The default BIOS handler just executes RTE/NOP. A game-installed
        # vector must run with the whole interrupted frame, including PR.
        pc = f"0x{i.addr:08x}u"
        return [f"if (!sat_default_trapa(0x{i.imm:02x}u, {pc}, r15, {self.status()})) {{",
                "    " + self.resume(pc), "}"]

    def emit_branch(self, i, slot, consts):
        # A later interpreter exit also reads PR when no STS appears.
        if self.needs_context:
            self.pr_read = True
        return super().emit_branch(i, slot, consts)

    def call_stmt(self, target_expr, tail=False, halt=False):
        # The switch default runs after the slot. The captured target and
        # this frame are still live even if the slot changed the jump register.
        if tail and self.cur in self.shared and target_expr == "g_":
            return [self.resume(target_expr)]
        return super().call_stmt(target_expr, tail, halt)

    def node_effect(self, a):
        rd, wr, call = super().node_effect(a)
        if self.insns[a].op == "trapa" or a in self.shared:
            rd |= {"pr", *(f"r{n}" for n in range(8, 15))}
        return rd, wr, call

    def own_table(self, i, size, base, extra):
        if (self.call_sites and size == 4 and getattr(self, "pr_targets", None) and i.op == "jmp"
                and not extra and base > i.addr and not base % 4):
            # A local pointer table can have cases on both sides. Its first
            # forward case bounds the scan. Never read through that code.
            stop, targets = base + 1024, []
            while base < stop and self.img.has(base, 4):
                v = self.img.u32(base)
                if v % 2 or not self.local(v) or v < self.entry:
                    break
                if v >= base:
                    stop = min(stop, v)
                targets.append(v)
                base += 4
            if len(targets) >= 2 and base == stop:
                return sorted(set(targets))
        return super().own_table(i, size, base, extra)


class PortTranslator(PortFlow):
    """A PC-relative load can read writable data, e.g. a font pointer installed after boot.
    The port has the live image. Keep the load and forget the initial value for later accesses."""

    def symexec(self, lo, hi, st=None):
        # Jump discovery must forget a mutable literal just as emission does.
        if not self.live_slots:
            return super().symexec(lo, hi, st)
        start = lo
        for pc in range(lo, hi, 2):
            i = self.img.insn(pc)
            if i.op == "mov.l@pc" and i.ea in self.live_slots:
                st = super().symexec(start, pc, st)
                st[f"r{i.n}"] = ("?",)
                start = pc + 2
        return super().symexec(start, hi, st)

    def own_table(self, i, size, base, extra):
        # An inline SH-2 switch can store signed offsets from the table itself.
        # The first case follows the table. The computed default stays intact.
        if self.call_sites and i.op == "jmp" and size == 2 and base == extra == i.addr + 4 and self.img.has(base, 2):
            length = self.img.u16(base)
            if 4 <= length <= 512 and not length % 2 and self.img.has(base, length):
                offsets = [self.img.u16(base + k) for k in range(0, length, 2)]
                if all(length <= v < 0x8000 and not v % 2 and self.img.has(base + v, 2)
                       and self.local(base + v) for v in offsets):
                    return [base + v for v in offsets]
        return super().own_table(i, size, base, extra)

    def discover(self):
        super().discover()
        if not self.call_sites:
            return
        for pc, decision in self.dec_used.items():
            if decision or self.insns[pc].op != "jmp":
                continue
            # A local PR continuation or a writable jump slot can dispatch to
            # a fragment sharing this frame. A C tail call loses its registers.
            if self.pr_targets or self.slot_source(pc):
                raise TranslateError(f"unresolved shared-frame jump at {pc:08x}")

    def emit_insn(self, i, consts):
        if i.op == "mov.l@pc" and i.ea in self.live_slots:
            self.use(f"r{i.n}")
            read = "sat_peek32" if self.promoted else "rd32"
            return [f"r{i.n} = {read}(0x{i.ea:08x}u);"]
        return super().emit_insn(i, consts)

    def const_step(self, i, consts):
        after = super().const_step(i, consts)
        if i.op == "mov.l@pc" and i.ea in self.live_slots:
            after.pop(f"r{i.n}", None)
        return after


class JumpValues:
    """Walk reaching definitions backwards, including branch delay slots.

    Only admit complete sets. All paths must give a local address and the
    emitted switch still tests the live target before using any local label.
    """
    def __init__(self, ft):
        self.ft = ft
        self.pred = defaultdict(list)
        for a, succ in ft.succ.items():
            end = a
            if ft.insns[a].delayed:
                self.pred[a + 2].append(a)
                end += 2
            for b in succ:
                self.pred[b].append(end)
        self.cache = {}

    def values(self, start, reg, depth=0):
        if depth > 24:
            return set()
        key = start, reg
        if key in self.cache:
            return self.cache[key]
        self.cache[key] = set()
        work, seen, result = [start], set(), set()
        while work:
            a = work.pop()
            if a in seen:
                continue
            seen.add(a)
            if a in self.ft.pr_targets or a == self.ft.entry:
                return set()
            for p in self.pred[a]:
                i = self.ft.insns[p]
                if i.op in ("jsr", "bsr", "bsrf"):
                    return set()
                if reg == "stack":
                    if i.op == "mov.l@-_st" and i.n == 15:
                        vals = self.values(p, i.m, depth + 1)
                    elif "r15" in writes(i):
                        return set()
                    else:
                        work.append(p)
                        continue
                elif f"r{reg}" in writes(i):
                    vals = self.definition(i, reg, depth + 1)
                else:
                    work.append(p)
                    continue
                if not vals or len(vals) > 256:
                    return set()
                result.update(vals)
        self.cache[key] = result
        return result

    def definition(self, i, reg, depth):
        ft, a = self.ft, i.addr
        if i.op == "mova":
            return {i.ea}
        if i.op == "mov":
            return self.values(a, i.m, depth)
        if i.op == "mov.l@pc":
            if i.ea not in ft.live_slots:
                return {ft.img.u32(i.ea)}
            # MOVA selects the slot. Its stored value can be a choice of
            # several MOVA results made in predecessor blocks.
            stores = [p for p, s in ft.insns.items() if s.op == "mov.l@_st" and s.n == 0
                      and p - 2 in ft.insns and ft.insns[p - 2].op == "mova"
                      and ft.insns[p - 2].ea == i.ea]
            if len(stores) == 1:
                p = stores[0]
                return self.values(p, ft.insns[p].m, depth)
        if i.op in ("mov.l@_ld", "mov.l@+_ld"):
            if reg == i.m and i.n != i.m:
                return {v + 4 for v in self.values(a, reg, depth)}
            if i.m == 15:
                return self.values(a, "stack", depth)
            ptrs = self.values(a, i.m, depth)
            if all(v % 4 == 0 and ft.img.has(v, 4) for v in ptrs):
                return {ft.img.u32(v) for v in ptrs}
        if i.op == "add":
            # MOVA base + scaled masked index selects one record.
            v = ft.symexec(ft.block_start(a), a + 2)[f"r{reg}"]
            if v[0] == "x" and v[1].startswith("and="):
                count, step = (int(x, 16) for x in v[1][4:].split(","))
                if count <= 256:
                    return {v[3] + k * v[2] * step for k in range(count)}
        return set()
