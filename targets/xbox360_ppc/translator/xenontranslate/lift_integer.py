"""LiftInteger methods for FunctionTranslator."""
from __future__ import annotations

from .lift_model import (
    ARITH_XO, Assign, CA, CR, CRB, Call, Comment, Const,
    FENCES, FP_A, FP_LOADS, FP_STORES, FP_X, INT_LOADS, INT_STORES, Insn,
    LOGIC, M64, NOPS, OV, R, RA0, SO, Store,
    TranslateError, U64, VECTOR_OPS, Var, X, ZERO, crname, disasm,
    lo32, mask32, mask64, q, rotmask, rotmask64, s, s32,
    s64, sext, u,
)


class LiftInteger:
    # ------------------------------------------------------------------------------------------------- lift
    def cr0(self, x):
        """CR0 of a dotted operation: from the low 32 bits of the result, signed (32-bit mode, MSR[SF]=0,
        shown by the game's own code below). The compiler counts with ints whose high word is left over from a zero-extending lwz:
        Too Human's _fptostr 82a6cce0 ends its digit loop with addic. r5,r5,-1; bgt, where r5 = decpt (lwz) + ndigits
        has the high word set when decpt is negative. A 64-bit test never ended the loop and wrote past the stack top.
        The CTR test in bc_cond reads the low 32 bits for the same reason."""
        return [Assign("c0lt", X.compare("<", s32(x), Const(0, "s32"))),
                Assign("c0gt", X.compare(">", s32(x), Const(0, "s32"))),
                Assign("c0eq", X.compare("==", lo32(x), Const(0, "u32"))), Assign("c0so", SO())]

    def cr1_fp(self):
        fp = Var("fpscr", "u32")
        return [Assign(f"c1{CRB[k]}", X.band(X.shr(fp, 31 - k), X.ONE)) for k in range(4)]

    def setcmp(self, crf, lt, gt, eq, so=None):
        return [Assign(f"c{crf}lt", lt), Assign(f"c{crf}gt", gt), Assign(f"c{crf}eq", eq),
                Assign(f"c{crf}so", so if so is not None else SO())]

    def sum_d(self, i):
        return X.add(RA0(i.ra), q(i.d))

    def sum_x(self, i):
        return X.add(RA0(i.ra), R(i.rb))

    def lift(self, i: Insn):
        o = i.op
        if o in VECTOR_OPS or o in ("mfvscr", "mtvscr"):
            from . import vmx
            return vmx.lift(self, i)
        m = getattr(self, "op_" + o.replace(".", "_dot"), None)
        if m is not None:
            return m(i)
        if o in ARITH_XO:
            return self.xo_arith(i)
        if o in LOGIC:
            return self.logic(i)
        if o in INT_LOADS:
            return self.int_load(i)
        if o in INT_STORES:
            return self.int_store(i)
        if o in FP_LOADS:
            return self.fp_load(i)
        if o in FP_STORES:
            return self.fp_store(i)
        if o in FP_A or o in FP_X:
            return self.fp_op(i)
        if o in FENCES and self.facts.port:   # guest threads run at once on host threads: the barrier is real (tc_rt.h)
            return [Store(FENCES[o], ZERO, ZERO)]
        if o in NOPS:
            return [Comment(o)] if self.comments else []
        raise TranslateError(f"unsupported instruction {o} at {i.addr:08x} ({disasm(i)})")

    # integer --------------------------------------------------------------------------------------------
    def op_addi(self, i):
        return [Assign(f"r{i.rd}", X.add(RA0(i.ra), q(i.simm)))]

    def op_addis(self, i):
        return [Assign(f"r{i.rd}", X.add(RA0(i.ra), q(i.simm << 16)))]

    def op_addic(self, i):
        a = R(i.ra)
        # CA is the carry out of the low 32 bits: the Xbox 360 runs its code in 32-bit mode (MSR[SF] = 0; Book I 3.3.9:
        # "in 32-bit mode CA reflects the carry out of bit 32"), the same mode cr0() and the CTR test are written for.
        return [Assign("ca", X.compare("<", lo32(X.add(a, q(i.simm))), lo32(a))), Assign(f"r{i.rd}", X.add(a, q(i.simm)))]

    def op_addic_dot(self, i):
        return self.op_addic(i) + self.cr0(R(i.rd))

    def op_subfic(self, i):
        a = R(i.ra)
        return [Assign("ca", X.compare("<=", lo32(a), u(i.simm & 0xFFFFFFFF))), Assign(f"r{i.rd}", X.sub(q(i.simm), a))]

    def op_mulli(self, i):
        return [Assign(f"r{i.rd}", X.binop("*", R(i.ra), q(i.simm), U64))]

    def carry_chain(self, d, x, y, cin):
        """rD = x + y + cin with CA = the carry out of the sum's low 32 bits (32-bit mode, op_addic; x, y: u64; cin: flag)."""
        t1, t2 = self.temp(U64), self.temp(U64)
        v1, v2 = Var(t1, U64), Var(t2, U64)
        return [Assign(t1, X.add(x, y)), Assign(t2, X.add(v1, X.cast(U64, cin))),
                Assign("ca", X.flag_or(X.compare("<", lo32(v1), lo32(x)), X.compare("<", lo32(v2), lo32(v1)))), Assign(f"r{d}", v2)]

    def xo_arith(self, i):
        o, d = i.op, i.rd
        a, b = R(i.ra), R(i.rb)
        out = []
        ov = None
        if i.oe and o not in ("add", "subf", "neg", "addc", "subfc"):
            raise TranslateError(f"{o}o at {i.addr:08x}: overflow (OE) not modelled")
        if o == "add":
            r = X.add(a, b)
            ov = (a, b, r)
            out.append(Assign(f"r{d}", r))
        elif o == "addc":
            r = X.add(a, b)
            ov = (a, b, r)
            out += [Assign("ca", X.compare("<", lo32(r), lo32(a))), Assign(f"r{d}", r)]
        elif o in ("adde", "addme", "addze", "subfe", "subfme", "subfze"):
            x = X.bnot(a) if o.startswith("subf") else a
            y = b if o in ("adde", "subfe") else q(-1) if o.endswith("me") else q(0)
            out += self.carry_chain(d, x, y, CA())
        elif o == "subf":
            r = X.sub(b, a)
            ov = (X.bnot(a), b, r)
            out.append(Assign(f"r{d}", r))
        elif o == "subfc":
            r = X.sub(b, a)
            ov = (X.bnot(a), b, r)
            out += [Assign("ca", X.compare("<=", lo32(a), lo32(b))), Assign(f"r{d}", r)]
        elif o == "neg":
            if i.oe:
                out += [Assign("ov", X.compare("==", a, q(1 << 63))), Assign("so", X.flag_or(SO(), OV()))]
            out.append(Assign(f"r{d}", X.neg(a)))
        elif o == "mulld":
            out.append(Assign(f"r{d}", X.binop("*", a, b, U64)))
        elif o in ("mullw", "mulhw", "mulhwu", "mulhd", "mulhdu", "divw", "divwu", "divd", "divdu"):
            out.append(Assign(f"r{d}", Call("ppc_" + o, [a, b], U64)))
        else:
            raise TranslateError(o)
        if ov is not None and i.oe:
            out = [Assign("ov", self.ov_expr(*ov)), Assign("so", X.flag_or(SO(), OV()))] + out
        if i.rc:
            out += self.cr0(R(d))
        return out

    def ov_expr(self, x, y, r):
        """Signed overflow of the 64-bit r = x + y: x and y have one sign and r the other."""
        return X.cast("u32", X.shr(X.band(X.bxor(x, r), X.bxor(y, r)), Const(63, U64)))

    def logic(self, i):
        o = i.op
        rs, d = R(i.rs), i.ra
        out = []
        if o in ("ori", "oris", "xori", "xoris", "andi.", "andis."):
            imm = i.uimm << 16 if o in ("oris", "xoris", "andis.") else i.uimm
            fn = {"o": X.bor, "x": X.bxor, "a": X.band}[o[0]]
            out.append(Assign(f"r{d}", fn(rs, q(imm))))
        elif o == "srawi":
            n = i.sh
            if n == 0:
                out += [Assign("ca", ZERO), Assign(f"r{d}", sext(rs))]
            else:
                out += [Assign("ca", X.flag_and(X.compare("<", s32(rs), s(0)),
                                                 X.compare("!=", X.band(lo32(rs), u((1 << n) - 1)), ZERO))),
                        Assign(f"r{d}", X.cast(U64, X.binop(">>", s32(rs), s(n), "s32")))]
        elif o == "sradi":
            n = i.sh
            if n == 0:
                out += [Assign("ca", ZERO), Assign(f"r{d}", rs)]
            else:
                out += [Assign("ca", X.flag_and(X.compare("<", s64(rs), Const(0, "s64")),
                                                 X.compare("!=", X.band(rs, q((1 << n) - 1)), q(0)))),
                        Assign(f"r{d}", X.cast(U64, X.binop(">>", s64(rs), Const(n, "s64"), "s64")))]
        elif o in ("cntlzw", "cntlzd"):
            out.append(Assign(f"r{d}", Call("ppc_" + o, [rs], U64)))
        elif o in ("extsb", "extsh", "extsw"):
            out.append(Assign(f"r{d}", X.cast(U64, X.cast({"extsb": "s8", "extsh": "s16", "extsw": "s32"}[o], rs))))
        else:
            rb = R(i.rb)
            if o in ("slw", "srw", "sld", "srd"):
                e = Call("ppc_" + o, [rs, rb], U64)
            elif o == "sraw":
                big = X.compare("!=", X.band(rb, q(0x20)), q(0))
                lost = X.cond(big, lo32(rs), X.band(lo32(rs), X.sub(X.shl(X.ONE, lo32(X.band(rb, q(31)))), X.ONE)))
                out.append(Assign("ca", X.flag_and(X.compare("<", s32(rs), s(0)), X.compare("!=", lost, ZERO))))
                e = Call("ppc_sraw", [rs, rb, s(0)], U64)
            elif o == "srad":
                big = X.compare("!=", X.band(rb, q(0x40)), q(0))
                lost = X.cond(big, rs, X.band(rs, X.sub(X.shl(q(1), X.band(rb, q(63))), q(1))))
                out.append(Assign("ca", X.flag_and(X.compare("<", s64(rs), Const(0, "s64")),
                                                    X.compare("!=", lost, q(0)))))
                e = Call("ppc_srad", [rs, rb, s(0)], U64)
            else:
                e = {"and": lambda: X.band(rs, rb), "or": lambda: X.bor(rs, rb) if i.rs != i.rb else rs,
                     "xor": lambda: X.bxor(rs, rb), "nand": lambda: X.bnot(X.band(rs, rb)),
                     "nor": lambda: X.bnot(X.bor(rs, rb)), "eqv": lambda: X.bnot(X.bxor(rs, rb)),
                     "andc": lambda: X.band(rs, X.bnot(rb)), "orc": lambda: X.bor(rs, X.bnot(rb))}[o]()
            out.append(Assign(f"r{d}", e))
        if i.rc:
            out += self.cr0(R(d))
        return out

    # rotates: the 32-bit ones rotate the low word doubled (ROTL32(low || low)) under a 64-bit mask
    # MASK(mb + 32, me + 32); with mb <= me the mask stays in the low word, so the result is the 32-bit rotate,
    # zero-extended. A wrapping mask (mb > me) also takes upper-word bits: DP's helper.
    def op_rlwinm(self, i):
        if i.mb <= i.me:
            e = X.cast(U64, rotmask(lo32(R(i.rs)), i.sh, mask32(i.mb, i.me)))
        else:
            e = Call("ppc_rlwinm", [R(i.rs), s(i.sh), s(i.mb), s(i.me)], U64)
        return [Assign(f"r{i.ra}", e)] + (self.cr0(R(i.ra)) if i.rc else [])

    def op_rlwnm(self, i):
        e = Call("ppc_rlwnm", [R(i.rs), R(i.rb), s(i.mb), s(i.me)], U64)
        return [Assign(f"r{i.ra}", e)] + (self.cr0(R(i.ra)) if i.rc else [])

    def op_rlwimi(self, i):
        if i.mb <= i.me:
            m = mask32(i.mb, i.me)
            e = X.bor(X.band(R(i.ra), q(~m & M64)), X.cast(U64, rotmask(lo32(R(i.rs)), i.sh, m)))
        else:
            e = Call("ppc_rlwimi", [R(i.ra), R(i.rs), s(i.sh), s(i.mb), s(i.me)], U64)
        return [Assign(f"r{i.ra}", e)] + (self.cr0(R(i.ra)) if i.rc else [])

    def op_rldicl(self, i):
        e = rotmask64(R(i.rs), i.sh, M64 >> i.mb)
        return [Assign(f"r{i.ra}", e)] + (self.cr0(R(i.ra)) if i.rc else [])

    def op_rldicr(self, i):
        e = rotmask64(R(i.rs), i.sh, (M64 << (63 - i.me)) & M64)
        return [Assign(f"r{i.ra}", e)] + (self.cr0(R(i.ra)) if i.rc else [])

    def op_rldic(self, i):
        e = rotmask64(R(i.rs), i.sh, mask64(i.mb, 63 - i.sh))
        return [Assign(f"r{i.ra}", e)] + (self.cr0(R(i.ra)) if i.rc else [])

    def op_rldimi(self, i):
        m = mask64(i.mb, 63 - i.sh)
        e = X.bor(X.band(R(i.ra), q(~m & M64)), rotmask64(R(i.rs), i.sh, m))
        return [Assign(f"r{i.ra}", e)] + (self.cr0(R(i.ra)) if i.rc else [])

    def op_rldcl(self, i):
        e = Call("ppc_rldcl", [R(i.rs), R(i.rb), s(i.mb)], U64)
        return [Assign(f"r{i.ra}", e)] + (self.cr0(R(i.ra)) if i.rc else [])

    def op_rldcr(self, i):
        e = Call("ppc_rldcr", [R(i.rs), R(i.rb), s(i.me)], U64)
        return [Assign(f"r{i.ra}", e)] + (self.cr0(R(i.ra)) if i.rc else [])

    # compares: L=0 compares the low words (cmpw, cmplw), L=1 the doublewords (cmpd, cmpld)
    def op_cmp(self, i):
        c = s64 if i.l else s32
        a, b = c(R(i.ra)), c(R(i.rb))
        eq = X.compare("==", R(i.ra), R(i.rb)) if i.l else X.compare("==", lo32(R(i.ra)), lo32(R(i.rb)))
        return self.setcmp(i.crfd, X.compare("<", a, b), X.compare(">", a, b), eq)

    def op_cmpi(self, i):
        if i.l:
            a, b = s64(R(i.ra)), Const(i.simm, "s64")
            eq = X.compare("==", R(i.ra), q(i.simm))
        else:
            a, b = s32(R(i.ra)), s(i.simm)
            eq = X.compare("==", lo32(R(i.ra)), u(i.simm))
        return self.setcmp(i.crfd, X.compare("<", a, b), X.compare(">", a, b), eq)

    def op_cmpl(self, i):
        a, b = (R(i.ra), R(i.rb)) if i.l else (lo32(R(i.ra)), lo32(R(i.rb)))
        return self.setcmp(i.crfd, X.compare("<", a, b), X.compare(">", a, b), X.compare("==", a, b))

    def op_cmpli(self, i):
        a, b = (R(i.ra), q(i.uimm)) if i.l else (lo32(R(i.ra)), u(i.uimm))
        return self.setcmp(i.crfd, X.compare("<", a, b), X.compare(">", a, b), X.compare("==", a, b))

    # CR / XER / SPR ----------------------------------------------------------------------------------------
    def crlogic(self, i):
        a, b = CR(i.crba), CR(i.crbb)
        o = i.op
        e = {"crand": lambda: X.flag_and(a, b), "cror": lambda: X.flag_or(a, b), "crxor": lambda: X.flag_xor(a, b),
             "crnand": lambda: X.lnot(X.flag_and(a, b)), "crnor": lambda: X.lnot(X.flag_or(a, b)),
             "creqv": lambda: X.lnot(X.flag_xor(a, b)), "crandc": lambda: X.flag_and(a, X.lnot(b)),
             "crorc": lambda: X.flag_or(a, X.lnot(b))}[o]()
        if i.crba == i.crbb and o in ("crxor", "creqv"):
            e = Const(0 if o == "crxor" else 1, "bool")
        return [Assign(crname(i.crbd), e)]

    op_crand = op_cror = op_crxor = op_crnand = op_crnor = op_creqv = op_crandc = op_crorc = crlogic

    def op_mcrf(self, i):
        if i.crfd == i.crfs:
            return []
        return [Assign(f"c{i.crfd}{x}", Var(f"c{i.crfs}{x}", "flag")) for x in CRB]

    def op_mfcr(self, i):
        e = ZERO
        for k in range(32):
            e = X.bor(e, X.shl(X.cast("u32", CR(k)), 31 - k)) if k != 31 else X.bor(e, X.cast("u32", CR(k)))
        return [Assign(f"r{i.rd}", X.cast(U64, e))]

    def op_mfocrf(self, i):
        self.notes.append(f"mfocrf at {i.addr:08x}: the whole CR (the other fields are undefined on hardware)")
        return self.op_mfcr(i)

    def op_mtcrf(self, i):
        out = []
        for fld in range(8):
            if i.crm & (0x80 >> fld):
                for j in range(4):
                    out.append(Assign(crname(4 * fld + j), X.band(X.shr(lo32(R(i.rs)), 31 - (4 * fld + j)), X.ONE)))
        return out

    op_mtocrf = op_mtcrf

    def op_mcrxr(self, i):
        return [Assign(f"c{i.crfd}lt", SO()), Assign(f"c{i.crfd}gt", OV()), Assign(f"c{i.crfd}eq", CA()),
                Assign(f"c{i.crfd}so", ZERO), Assign("so", ZERO), Assign("ov", ZERO), Assign("ca", ZERO)]

    def spr_var(self, spr):
        if spr == 8:
            return "lr"
        if spr == 9:
            return "ctr"
        if spr == 256:
            return "vrsave"
        if spr in (268, 284):
            return "tb"
        if spr in (269, 285):
            return "tbu"
        return f"spr{spr}"

    def op_mfspr(self, i):
        if i.spr == 1:
            e = X.bor(X.bor(X.bor(X.shl(X.cast("u32", SO()), 31), X.shl(X.cast("u32", OV()), 30)),
                            X.shl(X.cast("u32", CA()), 29)), Var("xbc", "u32"))
            return [Assign(f"r{i.rd}", X.cast(U64, e))]
        v = self.spr_var(i.spr)
        if v in ("tb", "tbu") and self.facts.port:       # the port reads the host clock (runtime tc_timebase)
            tb = Call("tc_timebase", [], U64)
            return [Assign(f"r{i.rd}", tb if v == "tb" else X.shr(tb, 32))]
        if v in ("tb", "tbu"):
            self.notes.append(f"time base read at {i.addr:08x}: a variable the function never sets (0)")
        if v == "vrsave":
            return [Assign(f"r{i.rd}", X.cast(U64, Var(v, "u32")))]
        return [Assign(f"r{i.rd}", Var(v, U64))]

    op_mftb = op_mfspr

    def op_mtspr(self, i):
        rs = R(i.rd)
        if i.spr == 1:
            w = lo32(rs)
            return [Assign("so", X.band(X.shr(w, 31), X.ONE)), Assign("ov", X.band(X.shr(w, 30), X.ONE)),
                    Assign("ca", X.band(X.shr(w, 29), X.ONE)), Assign("xbc", X.band(w, u(0x7F)))]
        v = self.spr_var(i.spr)
        if v == "vrsave":
            return [Assign(v, lo32(rs))]
        return [Assign(v, rs)]

    def op_mfmsr(self, i):
        self.notes.append(f"mfmsr at {i.addr:08x}: MSR is a variable (0 on entry)")
        return [Assign(f"r{i.rd}", Var("msr", U64))]

    def op_mtmsrd(self, i):
        self.notes.append(f"mtmsrd at {i.addr:08x}: MSR is a variable (interrupt state not modelled)")
        return [Assign("msr", R(i.rs))]

    op_mtmsr = op_mtmsrd

    def op_sc(self, i):
        raise TranslateError(f"sc at {i.addr:08x}: system call")

    def op_tw(self, i):
        self.notes.append(f"conditional trap at {i.addr:08x}: not modelled (a vector that fires it is invalid)")
        return [Comment("trap (not modelled)")]

    op_twi = op_td = op_tdi = op_tw
