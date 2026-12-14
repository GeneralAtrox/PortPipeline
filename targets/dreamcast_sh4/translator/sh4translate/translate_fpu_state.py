"""SH-4 FunctionTranslator methods, FpuState."""
from __future__ import annotations

from .translate_model import (
    FPSCR_PR, R, SYSR, U32, fpscr_pool_word, fpscr_restore, fpscr_spill, fpu_quiet_after, reads, writes
)


class FpuState:
    def fpscr_free(self):
        """The addresses of `sts fpscr,Rn` and `lds Rm,fpscr` that leave out nothing DP's judge compares: the value read goes only through
        `and`/`or` with constants that keep FR, SZ and PR (and RM and DN, where the function rounds anything) as they are, and register
        moves, into an lds of FPSCR; it is never stored, compared, handed to a callee that DP compares it on, returned or left in r8..r14.
        DP's runtime keeps FPSCR's FR, SZ and PR only, so such a read and write change nothing (TC 8c0611d8 sets the exception enables,
        Spawn 8c010080 clears RM before its own main loop). An `and` may also clear SZ and PR where the function has no fschg/fpchg: they
        are then 0 throughout, the mode the code is translated in (Spawn's library goes back to single precision before its calls). An
        `or` that sets either is double precision or paired moves, which DP's raw C (f32 only) cannot hold: `fpscr_why` says so."""
        if self._fpscr_free is not None:
            return self._fpscr_free
        stss = [a for a, i in self.insns.items() if i.op == "sts" and SYSR.get(i.imm) == "fpscr"]
        ldss = {a for a, i in self.insns.items() if i.op == "lds" and SYSR.get(i.imm) == "fpscr"}
        rounds = any(i.op.removesuffix(".dr") in ("fadd", "fsub", "fmul", "fdiv", "fmac", "fsqrt", "float", "fipr",
                                                  "ftrv", "fcnvsd", "fcnvds") for i in self.insns.values())
        keep = 0x00380000 | (0x00040003 if rounds else 0)   # FR, SZ, PR (and DN, RM)
        modes0 = not any(i.op in ("fschg", "fpchg") for i in self.insns.values())   # SZ = PR = 0 throughout
        fps = self.sig.fpscr_state
        mem = {a for a, i in self.insns.items() if i.op in ("sts.l", "lds.l") and SYSR.get(i.imm) == "fpscr"}
        # (an `sts.l fpscr,@-r15` saves the caller's FPSCR in the frame: its `lds.l @r15+,fpscr` restores it, fpu_modes
        # takes the modes saved; Speed Devils' renderers save it, fschg, and restore it in their epilogue)
        frame_saved = any(self.insns[a].op == "sts.l" and R(self.insns[a].n) == "r15" for a in mem)
        if (not stss or mem) and not (fps and (stss or ldss or mem)):
            self._fpscr_free = set()
            return self._fpscr_free

        def konst(i, c):
            o, n, m = i.op, R(i.n), R(i.m)
            c2 = self.const_step(i, c)
            if o in ("shll", "shll2", "shll8", "shll16") and n in c:
                c2[n] = (c[n] << {"shll": 1, "shll2": 2, "shll8": 8, "shll16": 16}[o]) & U32
            elif o == "not" and m in c:
                c2[n] = ~c[m] & U32
            return c2

        class Bad(Exception):
            pass

        used = set()
        # With meta fpscr_state the runtime holds the whole FPSCR (sh4_sts_fpscr reads it as the original does), so a value read
        # may go anywhere (tested, stored, handed on: SegaRally2's float compares test the cause bits and pass FPSCR to their
        # handler); only what an lds loads is checked. `xor` with a constant may flip PR (fpu_modes follows it), and `and`/`or`/
        # `xor` with a register whose possibly-set bits (msk) leave FR, SZ, PR (RM, DN) alone keeps them (pr_keep). An lds of a
        # value not followed so is still right where no FPU instruction whose meaning the modes change can run after it
        # (fpu_quiet_after: NFL 2K 8c0670e8 sets FPSCR from its parameter), and `lds.l` of a pool constant is that constant.
        self._pr_keep = set()

        def mstep(i, c, msk):
            """msk after i: {register: the bits it may have set} where fewer than all (constants, `and`, copies)."""
            o, n, m = i.op, R(i.n), R(i.m)
            g = {k: v for k, v in msk.items() if k not in writes(i)}

            def mk(r):
                return c[r] if r in c else msk.get(r, U32)
            v = (mk(n) & mk(m) if o == "and" else mk(n) | mk(m) if o in ("or", "xor") else mk(m) if o == "mov"
                 else mk("r0") & (i.imm & 0xff) if o == "and#" else mk("r0") | (i.imm & 0xff) if o in ("or#", "xor#")
                 else U32)
            if v != U32:
                g["r0" if o.endswith("#") else n] = v
            c2 = konst(i, c)    # (a constant is its own bits, kept where paths with different constants meet)
            g.update({r: c2[r] for r in writes(i) if r in c2})
            return g

        def step(st, i):
            may, must, c, neg, msk = st     # neg: copies held complemented (a `not`: Dynamite Cop 8c0da934 clears SZ so)
            o, n, m = i.op, R(i.n), R(i.m)
            rd = set(reads(i))
            msk2 = mstep(i, c, msk)
            if o == "sts" and SYSR.get(i.imm) == "fpscr":
                return may | {n}, must | {n}, konst(i, c), neg - {n}, msk2
            if o == "lds" and SYSR.get(i.imm) == "fpscr":
                if i.addr in ldss and (m in must and m not in neg or m not in may and fpscr_restore(self, i, c, rounds)
                                       or fps and fpu_quiet_after(self, i.addr)):
                    used.add(i.addr)
                    if fps and m in must and m not in neg:  # (fps: m still holds the FPSCR it loaded, followed on: the
                        return may, must, c, neg, msk2     # WinCE compiler's sts; xor PR; lds; op; xor PR; lds)
                    return may - {m}, must - {m}, c, neg, msk2    # its value is spent (a later read of m is ordinary)
                raise Bad
            if o == "lds.l" and SYSR.get(i.imm) == "fpscr":
                k = fpscr_pool_word(self, m, c)
                if not (k is not None and not k & 0x00100000 and (not rounds or k & 0x00040003 == 0x00040001)
                        or fpu_quiet_after(self, i.addr) or fps and m == "r15" and frame_saved):
                    raise Bad
                used.add(i.addr)
            if o == "sts.l" and SYSR.get(i.imm) == "fpscr":
                used.add(i.addr)
            if rd & may:
                if o == "not" and m in may and self.sig.fpscr_state:
                    return (may | {n}, (must | {n}) if m in must else must - {n}, konst(i, c),
                            (neg - {n}) | ({n} if m not in neg else set()), msk2)
                if fpscr_spill(self, i, may):
                    return may, must, konst(i, c), neg, msk2
                # (with fps a change that leaves this check is no FPSCR copy any more: an ordinary value, refused only
                # where an lds loads it; SegaRally2 8c089358 takes RM from it with `and #3`)
                if fps and modes0 and o == "xor" and n in may and m not in may and m in c:
                    if not c[m] & keep & ~FPSCR_PR:     # (PR flipped: followed; on the complement the same bits flip)
                        return may, must, konst(i, c), neg, msk2
                elif fps and o in ("and", "or", "xor") and n in may and m not in may and m not in c and m in msk:
                    if not msk[m] & (keep | FPSCR_PR):
                        self._pr_keep.add(i.addr)
                        return may, must, konst(i, c), neg, msk2
                elif o in ("and", "or") and (n in may and m not in may and m in c or fps and m in may and n not in may and n in c):
                    sw = n not in may   # (the constant in n, the copy in m: WinCE's `not r11,r11; sts fpscr,r12; and r12,r11`)
                    k, src = (c[n], m) if sw else (c[m], n)
                    if src in neg:   # on the complement: or k clears k, and k sets ~k
                        o, k = ("and" if o == "or" else "or"), ~k & U32
                    if self.sig.fpscr_state and modes0:
                        # PR is followed (fpu_modes: double precision code) and the runtime's FPSCR takes it (lds)
                        k = k & ~FPSCR_PR if o == "or" else k | FPSCR_PR
                    if o == "or" and k & 0x00180000:
                        self.fpscr_why = (f"it sets FPSCR.{'PR (double precision)' if k & FPSCR_PR else 'SZ'} "
                                          f"at {i.addr:08x}, which DP's raw C cannot follow")
                    if o == "and" and modes0:
                        k |= 0x00180000     # clearing SZ or PR keeps them 0 (PR: as fpu_modes follows it)
                    if (k & keep) == (keep if o == "and" else 0):
                        if sw:  # n becomes the copy (held complemented as m is)
                            return (may | {n}, (must | {n}) if m in must else must - {n}, konst(i, c),
                                    (neg - {n}) | ({n} if m in neg else set()), msk2)
                        return may, must, konst(i, c), neg, msk2
                    if not fps:
                        raise Bad
                elif o == "mov" and m in may:
                    return (may | {n}, (must | {n}) if m in must else must - {n}, konst(i, c),
                            (neg - {n}) | ({n} if m in neg else set()), msk2)
                if not fps:
                    raise Bad
            w = set(writes(i))
            return may - w, must - w, konst(i, c), neg - w, msk2

        def node(st, a):
            i = self.insns[a]
            slot = self.insns.get(a + 2) if i.delayed else None
            if slot:
                st = step(st, slot)
            if i.op in ("bsr", "bsrf", "jsr"):
                may = st[0]
                tgt = i.ea if i.op == "bsr" else st[2].get(R(i.n)) if i.op == "jsr" else None
                regs = (self.sig.callees or {}).get(tgt) if tgt is not None else None
                if may & {"r4", "r5", "r6", "r7"} and (regs is None or may & set(regs)) and not fps:
                    raise Bad
                if may & {"r0", "r1", "r2", "r3"} and self.call_helper and not fps:
                    raise Bad
                lost = {f"r{k}" for k in range(8)} | {"pr"}
                return (st[0] - lost, st[1] - lost, {k: v for k, v in st[2].items() if k not in lost}, st[3] - lost,
                        {k: v for k, v in st[4].items() if k not in lost})
            if not self.succ.get(a) and not fps:        # an exit: a return or a tail call
                if st[0] & ({f"r{k}" for k in range(8, 15)} | ({"r0", "r1"} if self.sig.ret != "void" or self.sp_input else set())):
                    raise Bad
            return step(st, i)

        def join(x, y):
            if (x[3] ^ y[3]) & (x[0] | y[0]):
                raise Bad
            return (x[0] | y[0], x[1] & y[1], {k: v for k, v in x[2].items() if y[2].get(k) == v}, x[3] | y[3],
                    {k: x[4][k] | y[4][k] for k in x[4].keys() & y[4].keys()})
        fin = {self.entry: (frozenset(), frozenset(), {}, frozenset(), {})}
        work = [self.entry]
        try:
            while work:
                x = work.pop()
                may, must, c, neg, msk = node((set(fin[x][0]), set(fin[x][1]), dict(fin[x][2]), set(fin[x][3]),
                                               dict(fin[x][4])), x)
                out = (frozenset(may), frozenset(must), c, frozenset(neg), msk)
                for y in self.succ.get(x, ()):
                    if y not in self.insns:
                        continue
                    old = fin.get(y)
                    new = out if old is None else join(old, out)
                    new = (frozenset(new[0]), frozenset(new[1]), new[2], frozenset(new[3]), new[4])
                    if new != old:
                        fin[y] = new
                        work.append(y)
        except Bad:
            self._fpscr_free = set()
            return self._fpscr_free
        self._fpscr_free = set(stss) | used
        return self._fpscr_free

    def fpul_use(self):
        """(named, written): whether the body reads or writes FPUL, and whether it writes it. FPUL is a register the
        callers and callees share (a Kamui or Ninja helper takes an argument or gives a result in it): a body that
        names it starts from the runtime's (sh4_fpul), hands it over before each call and at exit when it writes it
        (sh4_set_fpul) and takes it back after each call. The judge's mocked callee leaves FPUL as it was, so in the
        judge each of these is the value the C already holds."""
        if not hasattr(self, "_fpul_use"):
            wr = any("fpul" in (writes(i) or ()) for i in self.insns.values())
            rd = any("fpul" in (reads(i) or ()) for i in self.insns.values())
            self._fpul_use = (wr or rd, wr)
        return self._fpul_use

    def fpul_call(self, s, back=True):
        """s, a call's statements, with FPUL handed over before it and (back) taken back after it."""
        named, wr = self.fpul_use()
        if named:
            self.use("fpul")
        return (["sh4_set_fpul(fpul);"] if wr else []) + s + (["fpul = sh4_fpul();"] if named and back else [])
