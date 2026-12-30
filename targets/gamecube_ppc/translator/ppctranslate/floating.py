"""Gekko floating operations. Only the port workspace requests packed temporaries."""
from . import expr as X
from .decode import A_USES
from .expr import Call, Const, FZERO, Var, u
from .instructions import TranslateError, bitsf, fbits
from .ir import Assign
from .regs import CRB, F, P, U64


class FloatingOps:
    def fp_op(self, i):
        o = i.op
        d = i.f.get("frd")
        a = F(i.fra) if "fra" in i.f else None
        b = F(i.frb) if "frb" in i.f else None
        c = F(i.frc) if "frc" in i.f else None
        out = []
        sgl = False
        if o in ("fadd", "fadds", "fsub", "fsubs", "fmul", "fmuls"):  # px_fadd..: an invalid op gives the 750CL's NaN
            e, sgl = Call("px_" + o[:4], [a, c if o[1:4] == "mul" else b], "f64"), o.endswith("s")
        elif o in ("fdiv", "fdivs"):
            e, sgl = Call("px_fdiv", [a, b], "f64"), o.endswith("s")
            self.helpers.add("fdiv")
        elif o in ("fmadd", "fmsub", "fnmadd", "fnmsub"):
            e = Call("px_f" + o[-4:], [a, c, b], "f64")
            e = Call("px_fnm", [e], "f64") if o[1] == "n" else e
        elif o in ("fmadds", "fmsubs", "fnmadds", "fnmsubs"):
            e = Call("ppc_" + o, [a, c, b], "f64")
            sgl = None              # already single: ps1 takes it too
        elif o == "fres":
            e, sgl = Call("ppc_fres", [b], "f64"), True
        elif o == "frsqrte":
            e = Call("ppc_frsqrte", [b], "f64")
        elif o == "fsel":
            e = Call("ppc_fsel", [a, c, b], "f64")
        elif o == "frsp":
            e, sgl = b, True
        elif o in ("fctiw", "fctiwz"):
            e = Call("px_ctiw", [b, Call("ppc_" + o, [b], "s32")], "f64")
            self.helpers.add("ctiw")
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
            self.helpers.add("bits")
            e = bitsf(X.binop("|", Const(0xFFF8000000000000, U64), X.cast(U64, Var("fpscr", "u32")), U64))
        elif o == "mtfsf":
            self.helpers.add("bits")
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
        elif o == "fsqrt" or o == "fsqrts":
            raise TranslateError(f"{o} at {i.addr:08x}: not a 750CL instruction")
        else:
            raise TranslateError(f"unsupported instruction {o} at {i.addr:08x}")
        if sgl:
            e = X.fround(e)
        out.append(Assign(f"f{d}", e))
        if sgl or sgl is None:
            out.append(Assign(f"p{d}", F(d)))       # single-precision results fill ps1 too (750CL paired-single mode)
        if i.rc:
            out += self.cr1_fp()
        return out

    def ps_op(self, i):
        o = i.op
        d = i.f.get("frd")
        a0 = F(i.fra) if "fra" in i.f else None
        a1 = P(i.fra) if "fra" in i.f else None
        b0 = F(i.frb) if "frb" in i.f else None
        b1 = P(i.frb) if "frb" in i.f else None
        c0 = F(i.frc) if "frc" in i.f else None
        c1 = P(i.frc) if "frc" in i.f else None
        rnd = X.fround

        def ar(op, x, y):
            return rnd(Call({"+": "px_fadd", "-": "px_fsub", "*": "px_fmul"}[op], [x, y], "f64"))

        def div(x, y):
            self.helpers.add("fdiv")
            return rnd(Call("px_fdiv", [x, y], "f64"))

        def fma(fn, x, y, z):
            return Call("ppc_" + fn, [x, y, z], "f64")

        if o.startswith("ps_cmp"):
            x, y = (a0, b0) if o.endswith("0") else (a1, b1)
            un = X.flag_or(X.compare("!=", x, x), X.compare("!=", y, y))
            return self.setcmp(i.crfd, X.compare("<", x, y), X.compare(">", x, y), X.compare("==", x, y), un)
        if self.facts.port_simd and o not in ("ps_res", "ps_rsqrte"):
            # Keep both lane reads ahead of any write, even for ps_merge10 f1,f1,f1.
            # Unused halves must not keep unrelated loads alive or count as
            # f1 uses in the executable-wide return-kind analysis.
            if o.startswith("ps_merge"):
                a0, a1 = (a0, FZERO) if o[-2] == "0" else (FZERO, a1)
                b0, b1 = (b0, FZERO) if o[-1] == "0" else (FZERO, b1)
            elif o in ("ps_sum0", "ps_sum1"):
                a1, b0 = FZERO, FZERO
                c0, c1 = (FZERO, c1) if o == "ps_sum0" else (c0, FZERO)
            elif o in ("ps_muls0", "ps_muls1", "ps_madds0", "ps_madds1"):
                c0, c1 = (c0, FZERO) if o.endswith("0") else (FZERO, c1)
            uses = A_USES.get(o, "ab" if o.startswith("ps_merge") else "b")
            args = [Call("ppc_pair", [x, y], "PpcPair")
                    for k, x, y in (("a", a0, a1), ("c", c0, c1), ("b", b0, b1)) if k in uses]
            tmp = self.temp("PpcPair")
            pair = Var(tmp, "PpcPair")
            out = [Assign(tmp, Call("ppc_" + o, args, "PpcPair")),
                   Assign(f"f{d}", Call("ppc_lo", [pair], "f64")),
                   Assign(f"p{d}", Call("ppc_hi", [pair], "f64"))]
            return out + (self.cr1_fp() if i.rc else [])
        e0 = e1 = None
        if o == "ps_add":
            e0, e1 = ar("+", a0, b0), ar("+", a1, b1)
        elif o == "ps_sub":
            e0, e1 = ar("-", a0, b0), ar("-", a1, b1)
        elif o == "ps_mul":
            e0, e1 = ar("*", a0, c0), ar("*", a1, c1)
        elif o == "ps_div":
            e0, e1 = div(a0, b0), div(a1, b1)
        elif o == "ps_muls0":
            e0, e1 = ar("*", a0, c0), ar("*", a1, c0)
        elif o == "ps_muls1":
            e0, e1 = ar("*", a0, c1), ar("*", a1, c1)
        elif o in ("ps_madd", "ps_msub", "ps_nmadd", "ps_nmsub"):
            fn = "f" + o[3:] + "s"
            e0, e1 = fma(fn, a0, c0, b0), fma(fn, a1, c1, b1)
        elif o == "ps_madds0":
            e0, e1 = fma("fmadds", a0, c0, b0), fma("fmadds", a1, c0, b1)
        elif o == "ps_madds1":
            e0, e1 = fma("fmadds", a0, c1, b0), fma("fmadds", a1, c1, b1)
        elif o == "ps_sum0":
            e0, e1 = ar("+", a0, b1), c1
        elif o == "ps_sum1":
            e0, e1 = c0, ar("+", a0, b1)
        elif o == "ps_sel":
            e0, e1 = Call("ppc_fsel", [a0, c0, b0], "f64"), Call("ppc_fsel", [a1, c1, b1], "f64")
        elif o == "ps_res":  # fres's table estimate on each slot (TcPaired)
            e0, e1 = Call("ppc_fres", [b0], "f64"), Call("ppc_fres", [b1], "f64")
        elif o == "ps_rsqrte":  # frsqrte's table estimate, rounded to single
            e0, e1 = rnd(Call("ppc_frsqrte", [b0], "f64")), rnd(Call("ppc_frsqrte", [b1], "f64"))
        elif o == "ps_neg":
            e0, e1 = X.fneg(b0), X.fneg(b1)
        elif o == "ps_abs":
            e0, e1 = Call("ppc_fabs", [b0], "f64"), Call("ppc_fabs", [b1], "f64")
        elif o == "ps_nabs":
            e0, e1 = Call("ppc_fnabs", [b0], "f64"), Call("ppc_fnabs", [b1], "f64")
        elif o == "ps_mr":
            e0, e1 = b0, b1
        elif o.startswith("ps_merge"):
            e0 = a0 if o[-2] == "0" else a1
            e1 = b0 if o[-1] == "0" else b1
        else:
            raise TranslateError(f"unsupported instruction {o} at {i.addr:08x}")
        t0, t1 = self.temp("f64"), self.temp("f64")
        out = [Assign(t0, e0), Assign(t1, e1), Assign(f"f{d}", Var(t0, "f64")), Assign(f"p{d}", Var(t1, "f64"))]
        if i.rc:
            out += self.cr1_fp()
        return out
