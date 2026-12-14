"""LiftMemoryFloat methods for FunctionTranslator."""
from __future__ import annotations

from .lift_model import (
    Assign, CRB, Call, Const, F, R, Store, TranslateError,
    U64, Var, X, ZERO, bitsf, fbits, jtab, lo32,
    load, q, u,
)


class LiftMemoryFloat:
    # memory -----------------------------------------------------------------------------------------------
    def int_load(self, i):
        o = i.op
        if i.addr in self.jt_loads:
            return jtab.lift_load(self, i)
        upd = o.endswith("u") or o.endswith("ux")
        sm = self.sum_x(i) if "rb" in i.f else self.sum_d(i)
        out = []
        if upd:
            out.append(Assign(f"r{i.ra}", sm))
            sm = R(i.ra)
        ea = lo32(sm)
        base = o if o in ("lwarx", "ldarx", "lwbrx", "lhbrx") else o.rstrip("x").rstrip("u")
        if base in ("lwz", "lwarx"):
            e = X.cast(U64, load("rd32", ea))
        elif base in ("ld", "ldarx"):
            e = load("rd64", ea)
        elif base == "lwa":
            e = X.cast(U64, X.cast("s32", load("rd32", ea)))
        elif base == "lbz":
            e = X.cast(U64, load("rd8", ea))
        elif base == "lhz":
            e = X.cast(U64, load("rd16", ea))
        elif base == "lha":
            e = X.cast(U64, X.cast("s16", load("rd16", ea)))
        elif base == "lhbrx":
            e = X.cast(U64, Call("rd16r", [ea], "u16", load=True))
        elif base == "lwbrx":
            e = X.cast(U64, Call("rd32r", [ea], "u32", load=True))
        else:
            raise TranslateError(o)
        if base in ("lwarx", "ldarx") and self.facts.port:   # guest threads run at once: the reservation holds the value read
            out += [Store("tc_" + base, ea, ZERO), Assign(f"r{i.rd}", Call("tc_resv", [ea], U64, load=True))]
            return out
        if base in ("lwarx", "ldarx"):
            self.notes.append(f"{base} at {i.addr:08x}: a plain load (the reservation is not modelled)")
        out.append(Assign(f"r{i.rd}", e))
        return out

    def int_store(self, i):
        o = i.op
        upd = o.endswith("u") or o.endswith("ux")
        sm = self.sum_x(i) if "rb" in i.f else self.sum_d(i)
        ea = lo32(sm)
        rs = R(i.rs if "rs" in i.f else i.rd)
        base = o if o in ("stwcx.", "stdcx.", "stwbrx", "sthbrx") else o.rstrip("x").rstrip("u")
        out = []
        if base in ("stwcx.", "stdcx.") and self.facts.port:   # stores only if memory still holds the reserved value
            out.append(Store("tc_" + base[:-1], ea, lo32(rs) if base == "stwcx." else rs))
            if upd:
                out.append(Assign(f"r{i.ra}", sm))
            return out + self.setcmp(0, ZERO, ZERO, Call("tc_resv_ok", [ea], "u32", load=True))
        if base in ("stw", "stwcx."):
            out.append(Store("wr32", ea, lo32(rs)))
        elif base in ("std", "stdcx."):
            out.append(Store("wr64", ea, rs))
        elif base == "sth":
            out.append(Store("wr16", ea, X.cast("u16", rs)))
        elif base == "stb":
            out.append(Store("wr8", ea, X.cast("u8", rs)))
        elif base == "sthbrx":
            out.append(Store("wr16r", ea, X.cast("u16", rs)))
        elif base == "stwbrx":
            out.append(Store("wr32r", ea, lo32(rs)))
        else:
            raise TranslateError(o)
        if upd:
            out.append(Assign(f"r{i.ra}", sm))
        if base in ("stwcx.", "stdcx."):
            self.notes.append(f"{base} at {i.addr:08x}: always succeeds (the reservation is not modelled)")
            out += self.setcmp(0, ZERO, ZERO, X.ONE)
        return out

    def op_lmw(self, i):
        t = self.temp("u32")
        out = [Assign(t, lo32(self.sum_d(i)))]
        for k, r in enumerate(range(i.rd, 32)):
            out.append(Assign(f"r{r}", X.cast(U64, load("rd32", X.add(Var(t, "u32"), u(4 * k))))))
        return out

    def op_stmw(self, i):
        t = self.temp("u32")
        out = [Assign(t, lo32(self.sum_d(i)))]
        for k, r in enumerate(range(i.rd, 32)):
            out.append(Store("wr32", X.add(Var(t, "u32"), u(4 * k)), lo32(R(r))))
        return out

    def zero_line(self, i, size):
        t = self.temp("u32")
        out = [Assign(t, X.band(lo32(self.sum_x(i)), u((~(size - 1)) & 0xFFFFFFFF)))]
        for k in range(size // 8):
            out.append(Store("wr64", X.add(Var(t, "u32"), u(8 * k)), q(0)))
        return out

    def op_dcbz(self, i):
        self.notes.append(f"dcbz at {i.addr:08x}: zeroes 32 bytes")
        return self.zero_line(i, 32)

    def op_dcbz128(self, i):
        return self.zero_line(i, 128)

    def fp_load(self, i):
        o = i.op
        upd = o.endswith("u") or o.endswith("ux")
        sm = self.sum_x(i) if "rb" in i.f else self.sum_d(i)
        out = []
        if upd:
            out.append(Assign(f"r{i.ra}", sm))
            sm = R(i.ra)
        ea = lo32(sm)
        if o.startswith("lfs"):
            # px_lfs (emit.py): bit for bit, a signalling NaN too. Built round the load, so a store the forwarding answers it
            # from (wrf32d: ppc_single_bits, which narrows by bits) is widened the same way.
            out.append(Assign(f"f{i.rd}", Call("px_lfs", [load("rdf32", ea)], "f64")))
        else:
            out.append(Assign(f"f{i.rd}", load("rdf64", ea)))
        return out

    def fp_store(self, i):
        o = i.op
        upd = o.endswith("u") or o.endswith("ux")
        sm = self.sum_x(i) if "rb" in i.f else self.sum_d(i)
        ea = lo32(sm)
        fs = F(i.rs if "rs" in i.f else i.rd)
        if o == "stfiwx":
            out = [Store("wr32", ea, X.cast("u32", fbits(fs)))]
        elif o.startswith("stfs"):
            out = [Store("wrf32d", ea, fs)]
        else:
            out = [Store("wrf64", ea, fs)]
        if upd:
            out.append(Assign(f"r{i.ra}", sm))
        return out

    # floating point --------------------------------------------------------------------------------------
    def fp_op(self, i):
        o = i.op
        d = i.f.get("frd")
        a = F(i.fra) if "fra" in i.f else None
        b = F(i.frb) if "frb" in i.f else None
        c = F(i.frc) if "frc" in i.f else None
        out = []
        sgl = False
        if o in ("fadd", "fadds"):
            e, sgl = Call("px_fadd", [a, b], "f64"), o.endswith("s")   # emit.py: the sum with PowerPC's NaN result
        elif o in ("fsub", "fsubs"):
            e, sgl = Call("px_fsub", [a, b], "f64"), o.endswith("s")
        elif o in ("fmul", "fmuls"):
            e, sgl = Call("px_fmul", [a, c], "f64"), o.endswith("s")
        elif o in ("fdiv", "fdivs"):
            e, sgl = Call("px_fdiv", [a, b], "f64"), o.endswith("s")
        elif o in ("fmadd", "fmsub", "fnmadd", "fnmsub", "fmadds", "fmsubs", "fnmadds", "fnmsubs"):
            e = Call("ppc_" + o, [a, c, b], "f64")
        elif o in ("fsqrt", "fsqrts"):
            e = Call("ppc_" + o, [b], "f64")
        elif o == "fres":
            self.notes.append(f"fres at {i.addr:08x}: exact reciprocal (the estimate is not modelled)")
            e, sgl = Call("px_fdiv", [Const(1.0, "f64"), b], "f64"), True
        elif o == "frsqrte":
            self.notes.append(f"frsqrte at {i.addr:08x}: 1/sqrt to double precision (the estimate is not modelled)")
            e = Call("px_rsqrt", [b], "f64")
        elif o == "fsel":
            e = Call("ppc_fsel", [a, c, b], "f64")
        elif o == "frsp":
            e, sgl = b, True
        elif o in ("fctiw", "fctiwz"):
            e = bitsf(Call("ppc_fctiw_fpr", [Call("ppc_" + o, [b], "s32")], U64))
        elif o in ("fctid", "fctidz"):
            e = bitsf(X.cast(U64, Call("ppc_" + o, [b], "s64")))
        elif o == "fcfid":
            e = Call("ppc_fcfid", [fbits(b)], "f64")
        elif o == "fmr":
            e = b
        elif o == "fneg":
            e = X.fneg(b)
        elif o == "fabs":
            e = Call("ppc_fabs", [b], "f64")
        elif o == "fnabs":
            e = Call("ppc_fnabs", [b], "f64")
        elif o in ("fcmpu", "fcmpo"):
            un = X.flag_or(X.compare("!=", a, a), X.compare("!=", b, b))
            return self.setcmp(i.crfd, X.compare("<", a, b), X.compare(">", a, b), X.compare("==", a, b), un)
        elif o == "mffs":
            self.notes.append(f"mffs at {i.addr:08x}: FPSCR is a variable (exception bits not modelled)")
            e = bitsf(X.binop("|", Const(0xFFF8000000000000, U64), X.cast(U64, Var("fpscr", "u32")), U64))
        elif o == "mtfsf":
            mk = 0
            for k in range(8):
                if i.fm & (0x80 >> k):
                    mk |= 0xF << (28 - 4 * k)
            fp = Var("fpscr", "u32")
            out = [Assign("fpscr", X.bor(X.band(fp, u(~mk & 0xFFFFFFFF)),
                                         X.band(X.cast("u32", fbits(b)), u(mk))))]
            self.notes.append(f"mtfsf at {i.addr:08x}: FPSCR kept, rounding mode not modelled")
            return out + (self.cr1_fp() if i.rc else [])
        elif o == "mtfsfi":
            sh = 28 - 4 * i.crfd
            fp = Var("fpscr", "u32")
            return [Assign("fpscr", X.bor(X.band(fp, u(~(0xF << sh) & 0xFFFFFFFF)), u(i.imm << sh)))] + (
                self.cr1_fp() if i.rc else [])
        elif o in ("mtfsb0", "mtfsb1"):
            fp = Var("fpscr", "u32")
            bit = 1 << (31 - i.crbd)
            e2 = X.bor(fp, u(bit)) if o == "mtfsb1" else X.band(fp, u(~bit & 0xFFFFFFFF))
            return [Assign("fpscr", e2)] + (self.cr1_fp() if i.rc else [])
        elif o == "mcrfs":
            fp = Var("fpscr", "u32")
            return [Assign(f"c{i.crfd}{CRB[j]}", X.band(X.shr(fp, 31 - (4 * i.crfs + j)), X.ONE)) for j in range(4)]
        else:
            raise TranslateError(f"unsupported instruction {o} at {i.addr:08x}")
        if sgl:
            e = X.fround(e)
        out.append(Assign(f"f{d}", e))
        if i.rc:
            out += self.cr1_fp()
        return out
