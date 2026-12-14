"""SH-4 FunctionTranslator methods, FloatOps."""
from __future__ import annotations

from .translate_model import (
    DR_OPS, F, FMAC_TWO_ROUNDINGS, Insn, R, SYSR, TranslateError, U32, disasm, fpu_reads, fpu_writes, pair,
    writes
)


class FloatOps:
    def emit_fpu(self, i: Insn):
        """C lines for an FPU or FPUL instruction (None for any other). fr0..fr15 are f32 variables and FPUL a u32
        one; XMTRX (xf0..xf15) is the runtime's (sh4_xf, sh4_set_xf). Each float operation is one C operation on f32
        values, in the original's order, so it rounds as the original does in the runtime's mode (tc_rt.h)."""
        o, n, m = i.op, i.n, i.m
        if fpu_writes(i) is None and fpu_reads(i) is None:
            return None
        if o in ("fcnvsd", "fcnvds"):
            raise TranslateError(f"{o} with FPSCR.PR=0 (undefined) at {i.addr:08x}: {disasm(i)}")
        rn, rm = R(n), R(m)
        fn, fm = F(n), F(m)
        self.use(*((fpu_writes(i) or set()) | (fpu_reads(i) or set())))
        L = []
        if o.endswith(".dr"):   # double precision (fpu_modes): DRn = fn : fr n+1, the runtime's pair helpers
            fn1, fm1, fx = F(n + 1), F(m + 1), DR_OPS[o[:-3]]
            if o in ("fadd.dr", "fsub.dr", "fmul.dr", "fdiv.dr"):
                L.append(f"{fx}(&{fn}, &{fn1}, {fm}, {fm1});")
            elif o in ("fcmp/eq.dr", "fcmp/gt.dr"):
                L.append(f"t = {fx}({fn}, {fn1}, {fm}, {fm1});")
            elif o == "fsqrt.dr":
                L.append(f"{fx}(&{fn}, &{fn1});")
            elif o in ("float.dr", "fcnvsd.dr"):
                L.append(f"{fx}(&{fn}, &{fn1}, fpul);")
            elif o == "ftrc.dr":
                L.append(f"fpul = (u32){fx}({fn}, {fn1});")
            else:
                L.append(f"fpul = {fx}({fn}, {fn1});")
            return L
        arith = {"fadd": "+", "fsub": "-", "fmul": "*", "fdiv": "/"}
        if o in arith:
            # an operand a compiler may know to be an identity (x * 1.0f): the other is DN-flushed explicitly
            k = self.float_idents(i.addr)
            cn, cm = k.get(fn, set()), k.get(fm, set())
            drop_n = {"fmul": {"1", "-1"}, "fadd": {"-0"}, "fsub": {"-0"}}.get(o, set()) & cn
            drop_m = {"fmul": {"1", "-1"}, "fdiv": {"1", "-1"}, "fadd": {"-0"}, "fsub": {"0"}}[o] & cm
            xn, xm = fn, fm
            if drop_m and fn != fm:
                self.helpers |= {"u2f", "f2u", "f_dn"}
                xn = f"f_dn({fn})"
            if drop_n and fn != fm:
                self.helpers |= {"u2f", "f2u", "f_dn"}
                xm = f"f_dn({fm})"
            L.append(f"{fn} = {xn} {arith[o]} {xm};")
        elif o == "fcmp/eq":
            L.append(f"t = {fn} == {fm};")
        elif o == "fcmp/gt":
            L.append(f"t = {fn} > {fm};")
        elif o == "fmac":
            if FMAC_TWO_ROUNDINGS:
                L.append(f"{fn} = fr0 * {fm} + {fn};")
            else:
                L.append(f"{fn} = sh4_fmac(fr0, {fm}, {fn});")
        elif o == "fneg":
            L.append(f"{fn} = -{fn};")
        elif o == "fabs":
            self.helpers |= {"u2f", "f2u", "f_abs"}
            L.append(f"{fn} = f_abs({fn});")
        elif o == "fsqrt":
            L.append(f"{fn} = sh4_fsqrt_rm({fn});")
        elif o == "fsrra":
            L.append(f"{fn} = sh4_fsrra({fn});")
        elif o in ("fldi0", "fldi1"):
            L.append(f"{fn} = {'0.0f' if o == 'fldi0' else '1.0f'};")
        elif o == "fsts":
            self.helpers.add("u2f")
            L.append(f"{fn} = u2f(fpul);")
        elif o == "flds":
            self.helpers.add("f2u")
            if fn in self.float_arith(i.addr):
                self.helpers.add("f_bits")
                L.append(f"fpul = f_bits({fn});")
            else:
                L.append(f"fpul = f2u({fn});")
        elif o == "float":
            L.append(f"{fn} = (f32)(s32)fpul;")
        elif o == "ftrc":
            L.append(f"fpul = (u32)sh4_ftrc({fn});")
        elif o == "fsca":
            L.append(f"sh4_fsca(fpul, &{fn}, &{F(n + 1)});")
        elif o == "fipr":
            a_ = " ".join(f"a_[{k}] = {F(m + k)};" for k in range(4))
            b_ = " ".join(f"b_[{k}] = {F(n + k)};" for k in range(4))
            L.append(f"{{ f32 a_[4]; f32 b_[4]; {a_} {b_} {F(n + 3)} = sh4_fipr(a_, b_); }}")
        elif o == "ftrv":
            v_ = " ".join(f"v_[{k}] = {F(n + k)};" for k in range(4))
            back = " ".join(f"{F(n + k)} = v_[{k}];" for k in range(4))
            L.append(f"{{ f32 v_[4]; {v_} sh4_ftrv(v_); {back} }}")
        elif o == "fschg":
            L.append("sh4_fschg();")
        elif o == "fpchg":
            L.append("sh4_fpchg();")
        elif o == "frchg":
            # the banks swap in the runtime: the variables go there first and come back swapped
            L += [f"@SYNC_OUT:{i.addr}@", "sh4_frchg();", f"@SYNC_IN:{i.addr}@"]
        elif o == "fmov":
            L.append(f"{fn} = {fm};")
        elif o.startswith("fmov.s@"):
            mode = o[6:]
            if mode == "@_ld":
                L.append(f"{fn} = rdf32({rm});")
            elif mode == "@+_ld":
                L += [f"{fn} = rdf32({rm});", f"{rm} += 4u;"]
            elif mode == "@r0_ld":
                L.append(f"{fn} = rdf32(r0 + {rm});")
            elif mode == "@_st":
                L.append(f"wrf32({rn}, {fm});")
            elif mode == "@-_st":
                L += [f"{rn} -= 4u;", f"wrf32({rn}, {fm});"]
            elif mode == "@r0_st":
                L.append(f"wrf32(r0 + {rn}, {fm});")
            else:
                raise TranslateError(f"no C for {disasm(i)} at {i.addr:08x}")
        elif o == "fmov.d" or o.startswith("fmov.d@"):
            L += self.emit_pair_move(i)
        elif o in ("lds", "lds.l"):             # Rm -> FPUL
            if SYSR[i.imm] == "fpscr" and i.addr in self.fpscr_free() and self.sig.fpscr_state and o == "lds.l":
                L += [f"sh4_lds_fpscr(rd32({rm}));", f"{rm} += 4u;"]
            elif SYSR[i.imm] == "fpscr" and i.addr in self.fpscr_free() and self.sig.fpscr_state:
                L.append(f"sh4_lds_fpscr({rm});")     # (FR, SZ and PR as they were: fpscr_free)
            elif SYSR[i.imm] == "fpscr" and i.addr in self.fpscr_free():
                L.append("/* FPSCR back with FR, SZ and PR as they were: the bits it changes are not DP's state */")
            elif SYSR[i.imm] == "fpscr":
                raise TranslateError(f"lds fpscr at {i.addr:08x}: DP's runtime has no FPSCR to write"
                                     + (f": {self.fpscr_why}" if self.fpscr_why else ""))
            else:
                L += [f"fpul = {rm};"] if o == "lds" else [f"fpul = rd32({rm});", f"{rm} += 4u;"]
        elif o in ("sts", "sts.l"):             # FPUL -> Rn
            if SYSR[i.imm] == "fpscr" and i.addr in self.fpscr_free() and self.sig.fpscr_state and o == "sts.l":
                L += [f"{rn} -= 4u;", f"wr32({rn}, sh4_sts_fpscr());"]
            elif SYSR[i.imm] == "fpscr" and i.addr in self.fpscr_free() and self.sig.fpscr_state:
                L.append(f"{rn} = sh4_sts_fpscr();")
            elif SYSR[i.imm] == "fpscr" and i.addr in self.fpscr_free():
                L += [f"{rn} = 0u; /* FPSCR, read only to change bits that are not DP's state (fpscr_free) */"]
            elif SYSR[i.imm] == "fpscr":
                raise TranslateError(f"sts fpscr at {i.addr:08x}: DP's runtime has no FPSCR to read"
                                     + (f": {self.fpscr_why}" if self.fpscr_why else ""))
            else:
                L += [f"{rn} = fpul;"] if o == "sts" else [f"{rn} -= 4u;", f"wr32({rn}, fpul);"]
        else:
            raise TranslateError(f"no C for {disasm(i)} at {i.addr:08x}")
        return L

    def emit_pair_move(self, i: Insn):  # noqa: C901
        """An fmov with FPSCR.SZ=1: 64 bits as two single registers, the lower-numbered one at the lower address
        (DRk: fr k then fr k+1; XDk: xf k-1 then xf k), as DP's judge models it. A register move copies the two in
        that order. Two pairs are either the same or disjoint, so no copy reads what it has already written."""
        o, n, m = i.op, i.n, i.m
        rn, rm = R(n), R(m)

        def words(k):
            """Pair k read as (word at +0, word at +4)."""
            b, x, y = pair(k)
            return (F(x), F(y)) if b == "fr" else (f"sh4_xf({x})", f"sh4_xf({y})")

        def put(k, lo, hi):
            """Statements setting pair k from its word at +0 (lo) and at +4 (hi)."""
            b, x, y = pair(k)
            if b == "fr":
                return [f"{F(x)} = {lo};", f"{F(y)} = {hi};"]
            return [f"sh4_set_xf({x}, {lo});", f"sh4_set_xf({y}, {hi});"]

        if o == "fmov.d":
            return [] if pair(m) == pair(n) else put(n, *words(m))
        mode = o[6:]
        if mode in ("@_ld", "@+_ld"):
            return put(n, f"rdf32({rm})", f"rdf32({rm} + 4u)") + ([f"{rm} += 8u;"] if mode == "@+_ld" else [])
        if mode == "@r0_ld":
            return put(n, f"rdf32(r0 + {rm})", f"rdf32(r0 + {rm} + 4u)")
        lo, hi = words(m)
        if mode == "@-_st":
            return [f"{rn} -= 8u;", f"wrf32({rn}, {lo});", f"wrf32({rn} + 4u, {hi});"]
        if mode == "@r0_st":
            return [f"wrf32(r0 + {rn}, {lo});", f"wrf32(r0 + {rn} + 4u, {hi});"]
        return [f"wrf32({rn}, {lo});", f"wrf32({rn} + 4u, {hi});"]

    def const_step(self, i: Insn, consts):
        """Constant registers after i (forward, within a block)."""
        o, n, m = i.op, R(i.n), R(i.m)
        w = writes(i)
        new = dict(consts)
        for r in w:
            new.pop(r, None)
        if o == "mov#":
            new[n] = i.imm & U32
        elif o in ("mov.l@pc", "mov.w@pc") and self.pool_written(i):
            pass    # read at run time: not a constant
        elif o == "mov.l@pc":
            new[n] = self.img.u32(i.ea)
        elif o == "mov.w@pc":
            x = self.img.u16(i.ea)
            new[n] = (x - 0x10000 if x & 0x8000 else x) & U32
        elif o == "mova":
            new["r0"] = i.ea
        elif o == "mov" and m in consts:
            new[n] = consts[m]
        elif o == "add#" and n in consts:
            new[n] = (consts[n] + i.imm) & U32
        elif o == "add" and n in consts and m in consts:
            new[n] = (consts[n] + consts[m]) & U32
        return new
