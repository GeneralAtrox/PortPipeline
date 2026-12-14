"""LiftControl methods for FunctionTranslator."""
from __future__ import annotations

from .lift_model import (
    Assign, Block, CALL_CLOBBERS, CR, CallS, Clobber, Comment, Const,
    F, FZERO, Goto, If, Insn, R, Ret, Switch,
    TranslateError, U64, Var, X, disasm, fbits, jtab, lo32,
    load, q, re,
)


class LiftControl:
    # -------------------------------------------------------------------------------------------- helpers
    def temp(self, ty):
        n = f"t{self.ntemp}"
        self.ntemp += 1
        self.temps[n] = ty
        return n

    def label(self, a):
        return f"L_{a:08x}"

    def synth(self, stmts, term, hint):
        self.nsyn += 1
        b = Block(f"L_{hint}_{self.nsyn}")
        b.stmts, b.term = stmts, term
        self.extra.append(b)
        return b.label

    def ret_expr(self):
        r = self.sig.ret
        if r == "void":
            return None
        if r in ("u64", "s64", "u32", "s32"):
            return X.cast(r, R(3))
        if r == "f64":
            return F(1)
        if r == "f32":
            return X.cast("f32", F(1))
        raise TranslateError(f"return type {r}")

    def call(self, target, addr, tail=False):
        """The statements of a call: TcArgs, tc_call/tc_callf, then the mocked callee's clobbers."""
        auto = True
        args = []
        if isinstance(target, Const) and self.sig.callees is not None:
            regs = self.sig.callees.get(target.v & 0xFFFFFFFF)
            if regs is not None:
                auto = False
                for rg in regs:
                    k = int(rg[1:])
                    if rg[0] == "r":
                        args.append(("r", k - 3, R(k)))
                    elif rg[0] == "f":
                        args.append(("f", k - 1, F(k)))
                    elif rg[0] == "s":
                        args.append(("s", k, self.stack_arg(k)))
        out = [CallS(target, args, addr, auto=auto)]
        # the mock leaves alone the volatile registers the callee never writes (meta "keeps"); the rest it zeroes. The
        # judge's keeps are those of a bl (TcPrepare.keeps): a tail branch, like a call through a register, zeroes them
        # all (TcOracle.clobbered), which the exit-state form sees (Too Human 82e72728's b 82dbf070 kept r4..r8, f2..f12)
        keeps = (self.sig.keeps or {}).get(target.v & 0xFFFFFFFF, ()) if isinstance(target, Const) else ()
        if self.facts.port and isinstance(target, Const) and self.sig.keeps:
            # A branch island writes r11 and CTR only. The leaf's proof of
            # preserved arguments survives the indirect branch in the thunk.
            dest = self.branch_island(target.v & 0xFFFFFFFF)
            if dest is not None:
                keeps = set(self.sig.keeps.get(dest, ())) - {"r11"}
        if tail and not self.facts.port:
            keeps = ()
        out += [Clobber(r, FZERO if r[0] == "f" else q(0)) for r in CALL_CLOBBERS if r not in keeps]
        if not tail:
            out.append(Assign("lr", q(addr + 4)))
        return out

    def stack_arg(self, k):
        return load("rd64", lo32(X.add(R(1), q(self.facts.stack_args + 8 * k))))

    def tail(self, target, addr):
        return self.call(target, addr, tail=True), Ret(self.ret_expr())

    # ------------------------------------------------------------------------------------------------ build
    def build(self):
        from .eh import land_of
        conts = land_of(self.facts, self.entry) or ()
        for c in conts:                    # gen-time validation put them in the parent's range; the body must hold them too
            if not self.in_body(c):
                raise TranslateError(f"catch continuation {c:08x} is outside the function's body")
        self.explore(conts)
        addrs = sorted(self.reach)
        entry = Block("L_entry")
        st = entry.stmts
        if self.facts.port:
            st.append(Assign("r1", X.cast(U64, Var("sp0", "u32"))))   # emit.py: u32 sp0 = tc_sp (set by tc_call)
            st.append(Assign("r12", X.cast(U64, Var("tcr12", "u32"))))   # a funclet (a __finally block) reads its parent frame from r12
            from .fn_parts import is_funclet
            if is_funclet(self.dol, self.entry):
                for k in range(18):
                    st.append(Assign(f"r{14 + k}", Var(f"tcnv{k}", "u64")))
        else:
            st.append(Assign("r1", q(self.facts.entry_sp)))
        for r in ("r2", "r13"):
            if r == "r13" and self.facts.port:
                st.append(Assign(r, X.cast(U64, Var("tcr13", "u32"))))   # each guest thread has its own processor block
            elif r in self.facts.fixed:
                st.append(Assign(r, q(self.facts.fixed[r])))
        st.append(Assign("lr", q(self.facts.sentinel)))
        for name, kind, stg, off in self.sig.params:
            pv = Var(name, kind)
            if re.fullmatch(r"r([3-9]|10)", stg):
                st.append(Assign(stg, fbits(pv) if kind == "f64" else X.cast(U64, pv)))  # f64: the register's bits
            elif re.fullmatch(r"f([1-9]|1[0-3])", stg):
                st.append(Assign(stg, X.cast("f64", pv)))
            elif stg == "stack":
                pass                          # read from the caller's frame like the original does
            else:
                raise TranslateError(f"parameter storage {stg}")
        entry.term = Goto(self.label(self.entry))
        self.blocks = [entry]
        cur = None
        last = None
        for a in addrs:
            if cur is None or a in self.leaders or a - 4 not in self.reach:
                if cur is not None and cur.term is None:
                    self.fall_out(cur, last)
                cur = Block(self.label(a), a)
                self.blocks.append(cur)
            last = a
            i = self.insn(a)
            if self.comments:
                cur.stmts.append(Comment(f"{a:08x}  {disasm(i)}"))
            term = self.lift_control(i, cur)
            if term is not None:
                cur.term = term
                cur = None
                continue
        if cur is not None and cur.term is None:
            self.fall_out(cur, last)
        for b in self.blocks:
            if b.term is None:
                raise TranslateError(f"block {b.label} without terminator")
        self.blocks += self.extra
        return self.blocks

    def fall_out(self, cur, last):
        """cur ends without a branch after the instruction at last: it goes on at last + 4."""
        a = last + 4
        if a in self.reach:
            cur.term = Goto(self.label(a))
        else:
            st2, t = self.tail(q(a), a)
            cur.stmts += st2
            cur.term = t

    def fall(self, i):
        a = i.addr + 4
        if self.in_body(a):
            return self.label(a)
        st, t = self.tail(q(a), a)
        return self.synth(st, t, f"{a:08x}_fall")

    def bc_cond(self, i, stmts):
        bo, bi = i.bo, i.bi
        c = Const(1, "bool")
        if not bo & 4:
            stmts.append(Assign("ctr", X.sub(Var("ctr", U64), q(1))))
            # The test sees CTR's low 32 bits (32-bit mode, MSR[SF]=0): a count made by neg of a zero-extended word (Too Human's float formatter
            # 82a62d10, memset(p, '0', -decpt)) has its high half set, and a 64-bit test ran memset's byte loop past the count and
            # its word loop 0x0fffffff times (the "0000" fill)
            c = X.compare("==" if bo & 2 else "!=", lo32(Var("ctr", U64)), Const(0, "u32"))
        if not bo & 0x10:
            b = CR(bi) if bo & 8 else X.lnot(CR(bi))
            c = X.logic("&&", c, X.truthy(b)) if not isinstance(c, Const) else X.truthy(b)
        return c

    def branch_island(self, target):
        """Resolve an exact lis/addi/mtctr/bctr DLL thunk, including signed addi."""
        image = self.dol
        if not image.has(target, 16):
            return None
        first = image.u32(target)
        if first >> 16 != 0x3D60:
            return None
        low = image.u32(target + 4)
        if (low >> 16 != 0x396B or image.u32(target + 8) != 0x7D6903A6 or
                image.u32(target + 12) != 0x4E800420):
            return None
        return ((first << 16) + ((low & 0xFFFF) ^ 0x8000) - 0x8000) & 0xFFFFFFFF

    def stack_probe(self, target):
        """XDK stack probe, sometimes called through a DLL branch island.

        The port commits the guest stack up front. This leaf only reads a
        word per page. Treating it as a normal call loses live arguments
        and r12, the signed adjustment used by the following stwux.
        """
        image = self.dol
        dest = self.branch_island(target)
        if dest is not None:
            target = dest
        if not image.has(target, 4) or image.u32(target) != 0x7D6C00D0:
            return False
        words = (0x7D6C00D0, 0x380B0FFF, 0x7C006671, 0x4C810020, 0x7C2B0B78,
                 0x7C0903A6, 0x840BF000, 0x4200FFFC, 0x4E800020)
        return image.has(target, len(words) * 4) and all(
            image.u32(target + 4 * n) == word for n, word in enumerate(words))

    def lift_control(self, i: Insn, cur: Block):
        """Lift i into cur; a terminator when i ends the block."""
        o, a = i.op, i.addr
        st = cur.stmts
        if o == "b":
            if i.lk and self.facts.port and self.stack_probe(i.target):
                return None
            h = self.is_helper(i.target)
            if h is not None:
                for x in h:
                    st += self.lift(x)
                if i.lk:
                    return None
                return Ret(self.ret_expr())   # a branch to a helper: its blr returns from this function
            if i.lk:
                if i.target == a + 4:
                    st.append(Assign("lr", q(a + 4)))
                    return None
                if self.in_body(i.target) and i.target != self.entry:     # (to the entry: recursion, a call)
                    raise TranslateError(f"bl into its own body at {a:08x}")
                st += self.call(q(i.target), a)
                return None
            if self.in_body(i.target):
                return Goto(self.label(i.target))
            s2, t = self.tail(q(i.target), a)
            st += s2
            return t
        if o == "bc":
            always = (i.bo & 0x14) == 0x14
            if i.lk:
                c = self.bc_cond(i, st)
                st.append(Assign("lr", q(a + 4)))
                if always:
                    st += self.call(q(i.target), a)
                    return Goto(self.fall(i))
                nxt = self.fall(i)
                lab = self.synth(self.call(q(i.target), a), Goto(nxt), f"{a:08x}_call")
                return If(c, lab, nxt)
            c = self.bc_cond(i, st)
            if self.in_body(i.target):
                yes = self.label(i.target)
            else:
                s2, t = self.tail(q(i.target), a)
                if always:
                    st += s2
                    return t
                yes = self.synth(s2, t, f"{a:08x}_tail")
            if always:
                return Goto(yes)
            return If(c, yes, self.fall(i))
        if o == "bclr":
            always = (i.bo & 0x14) == 0x14
            if i.lk:
                tgt = self.temp(U64)
                st.append(Assign(tgt, Var("lr", U64)))
                c = self.bc_cond(i, st)
                st.append(Assign("lr", q(a + 4)))
                calls = self.call(Var(tgt, U64), a)
                if always:
                    st += calls
                    return Goto(self.fall(i))
                nxt = self.fall(i)
                return If(c, self.synth(calls, Goto(nxt), f"{a:08x}_call"), nxt)
            c = self.bc_cond(i, st)
            if always:
                return Ret(self.ret_expr())
            return If(c, self.synth([], Ret(self.ret_expr()), f"{a:08x}_ret"), self.fall(i))
        if o == "bcctr":
            always = (i.bo & 0x14) == 0x14
            if not i.bo & 4:
                raise TranslateError(f"bcctr decrementing CTR at {a:08x} (invalid form)")
            c = self.bc_cond(i, st)
            ctr = Var("ctr", U64)
            if i.lk:
                tgt = self.temp(U64)
                st.append(Assign(tgt, ctr))
                st.append(Assign("lr", q(a + 4)))
                calls = self.call(Var(tgt, U64), a)
                if always:
                    st += calls
                    return Goto(self.fall(i))
                nxt = self.fall(i)
                return If(c, self.synth(calls, Goto(nxt), f"{a:08x}_call"), nxt)
            if always and a in self.jt_plans:
                s2, t = self.tail(Var("g_", "u32"), a)
                return jtab.switch(self, a, s2 + [t])
            if always and a in self.tables:
                cases = []
                for t in dict.fromkeys(self.tables[a]):
                    cases.append((t, self.label(t)))
                s2, t = self.tail(ctr, a)   # no case: the CTR the code loaded, all 64 bits
                return Switch(ctr, cases, s2 + [t])
            s2, t = self.tail(ctr, a)
            if always:
                st += s2
                return t
            return If(c, self.synth(s2, t, f"{a:08x}_tail"), self.fall(i))
        if o in ("rfid", "hrfid"):
            self.notes.append(f"{o} at {a:08x}: returns")
            return Ret(self.ret_expr())
        if o in ("tw", "twi", "td", "tdi") and i.to == 31:
            self.notes.append(f"trap at {a:08x}: ends the function")
            return Ret(self.ret_expr())
        st += self.lift(i)
        return None
