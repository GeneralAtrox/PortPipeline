"""Gekko block discovery and branch lifting for FunctionTranslator."""
import re

from . import expr as X
from .decode import Insn, disasm
from .expr import Call, Const, Var, ZERO, u
from .instructions import TranslateError
from .ir import Assign, Block, Comment, Goto, If, Ret, Switch
from .regs import CR
from .system import MSR_ENTRY


class ControlOps:
    def explore(self):
        seen, leaders, work = set(), {self.entry}, [self.entry]
        self.tables = {}
        while work:
            a = work.pop()
            while a not in seen:
                if not self.in_body(a):
                    break
                seen.add(a)
                i = self.insn(a)
                if i.op == "illegal":
                    raise TranslateError(f"invalid instruction word {i.word:08x} at {a:08x}")
                nxt, ends = self.successors(i)
                for t in nxt:
                    if self.in_body(t) and t not in seen:
                        work.append(t)
                    if self.in_body(t) and (ends or t != a + 4):
                        leaders.add(t)
                if ends:
                    if self.in_body(a + 4):
                        leaders.add(a + 4)
                    if a + 4 not in nxt:
                        break
                a += 4
        self.reach = seen
        self.leaders = leaders

    def successors(self, i: Insn):
        """(in-body successors, ends_block)."""
        a, o = i.addr, i.op
        if o == "b":
            if i.lk:
                h = self.is_helper(i.target)
                if h is not None and any(x.op == "mtspr" for x in h):
                    return [], True          # the restore helper's blr returns from this function
                return [a + 4], False
            return ([i.target] if self.in_body(i.target) else []), True
        if o == "bc":
            always = (i.bo & 0x14) == 0x14
            if i.lk:
                return [a + 4], True
            out = [] if always else [a + 4]
            if self.in_body(i.target):
                out.append(i.target)
            return out, True
        if o == "bclr":
            always = (i.bo & 0x14) == 0x14
            if i.lk:
                return [a + 4], True
            return ([] if always else [a + 4]), True
        if o == "bcctr":
            always = (i.bo & 0x14) == 0x14
            if i.lk:
                return [a + 4], True
            if always:
                tab = self.jump_table(i)
                if tab is not None:
                    self.tables[a] = tab
                    return sorted(set(tab)), True
                return [], True
            return [a + 4], True
        if o == "rfi" or (o in ("tw", "twi") and i.to == 31):
            return [], True
        return [a + 4], False

    def build(self):
        self.explore()
        addrs = sorted(self.reach)
        insns = [self.dol.insn(a) for a in addrs]
        self.recursive = bool(self.indirect_self) or any(
            i.op in ("b", "bc") and i.lk and i.target == self.entry for i in insns)
        for a in addrs:
            i = self.dol.insn(a)
            if i.op == "mtspr" and 912 <= i.spr <= 919:
                self.gqr_written.add(i.spr - 912)
        entry = Block("L_entry")
        st = entry.stmts
        st.append(Assign("r1", u(self.facts.entry_sp)))
        for r in ("r2", "r13"):
            if r in self.facts.fixed:
                st.append(Assign(r, u(self.facts.fixed[r])))
        st.append(Assign("lr", u(self.facts.sentinel)))
        for k in range(8):
            if f"gqr{k}" in self.facts.fixed:
                st.append(Assign(f"gqr{k}", u(self.facts.fixed[f"gqr{k}"])))
        if any(self.dol.insn(a).op in ("mfmsr", "mtmsr") for a in addrs):
            st.append(Assign("msr", u(MSR_ENTRY)))
        for name, kind, stg, off in self.sig.params:
            pv = Var(name, kind)
            if re.fullmatch(r"r([3-9]|10)", stg):
                if kind == "f32":             # Ghidra typed an integer register float: it holds the float's bits
                    st.append(Assign(stg, Call("px_s2w", [pv], "u32")))
                elif kind == "f64":
                    raise TranslateError(f"f64 parameter {name} in {stg}")
                else:
                    st.append(Assign(stg, X.to_u32(pv)))
            elif re.fullmatch(r"f[1-8]", stg):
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
            st2, t = self.tail(u(a), a)
            cur.stmts += st2
            cur.term = t

    def fall(self, i):
        a = i.addr + 4
        if self.in_body(a):
            return self.label(a)
        st, t = self.tail(u(a), a)
        return self.synth(st, t, f"{a:08x}_fall")

    def bc_cond(self, i, stmts, ctr_ok=True):
        bo, bi = i.bo, i.bi
        c = Const(1, "bool")
        if not bo & 4:
            stmts.append(Assign("ctr", X.sub(Var("ctr", "u32"), X.ONE)))
            z = X.compare("==" if bo & 2 else "!=", Var("ctr", "u32"), ZERO)
            c = z
        if not bo & 0x10:
            b = CR(bi) if bo & 8 else X.lnot(CR(bi))
            c = X.logic("&&", c, X.truthy(b)) if not isinstance(c, Const) else X.truthy(b)
        return c

    def indirect_call(self, i, cur, condition, target):
        nxt = self.fall(i)
        calls = self.call(target, i.addr)
        always = (i.bo & 0x14) == 0x14
        if i.addr not in self.indirect_self:
            if always:
                cur.stmts += calls
                return Goto(nxt)
            return If(condition, self.synth(calls, Goto(nxt), f"{i.addr:08x}_call"), nxt)

        direct = self.synth(self.self_call(i.addr), Goto(nxt), "recurse")
        external = self.synth(calls, Goto(nxt), "call")
        dispatch = If(X.compare("==", target, u(self.entry)), direct, external)
        if always:
            return dispatch
        return If(condition, self.synth([], dispatch, "dispatch"), nxt)

    def lift_control(self, i: Insn, cur: Block):
        """Lift i into cur; a terminator when i ends the block."""
        o, a = i.op, i.addr
        st = cur.stmts
        if o == "b":
            if i.lk:
                h = self.is_helper(i.target)
                if h is not None:
                    returns = False
                    for x in h:
                        st += self.lift(x)
                        if x.op == "mtspr":
                            returns = True
                    if returns:
                        return Ret(self.ret_expr())
                    return None
                if i.target == a + 4:
                    st.append(Assign("lr", u(a + 4)))
                    return None
                if self.in_body(i.target) and i.target != self.entry:     # (to the entry: recursion, a call)
                    raise TranslateError(f"bl into its own body at {a:08x}")
                if self.recursive and i.target == self.entry:
                    st += self.self_call(a)
                    return None
                st += self.call(u(i.target), a)
                return None
            if self.in_body(i.target):
                return Goto(self.label(i.target))
            s2, t = self.tail(u(i.target), a)
            st += s2
            return t
        if o == "bc":
            always = (i.bo & 0x14) == 0x14
            if i.lk:
                c = self.bc_cond(i, st)
                st.append(Assign("lr", u(a + 4)))
                calls = self.self_call(a) if i.target == self.entry else self.call(u(i.target), a)
                if always:
                    st += calls
                    return Goto(self.fall(i))
                nxt = self.fall(i)
                lab = self.synth(calls, Goto(nxt), f"{a:08x}_call")
                return If(c, lab, nxt)
            c = self.bc_cond(i, st)
            if self.in_body(i.target):
                yes = self.label(i.target)
            else:
                s2, t = self.tail(u(i.target), a)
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
                tgt = self.temp("u32")
                st.append(Assign(tgt, Var("lr", "u32")))
                c = self.bc_cond(i, st)
                st.append(Assign("lr", u(a + 4)))
                return self.indirect_call(i, cur, c, Var(tgt, "u32"))
            c = self.bc_cond(i, st)
            if always:
                return Ret(self.ret_expr())
            return If(c, self.synth([], Ret(self.ret_expr()), f"{a:08x}_ret"), self.fall(i))
        if o == "bcctr":
            always = (i.bo & 0x14) == 0x14
            if not i.bo & 4:
                raise TranslateError(f"bcctr decrementing CTR at {a:08x} (invalid form)")
            c = self.bc_cond(i, st)
            ctr = Var("ctr", "u32")
            if i.lk:
                tgt = self.temp("u32")
                st.append(Assign(tgt, ctr))
                st.append(Assign("lr", u(a + 4)))
                return self.indirect_call(i, cur, c, Var(tgt, "u32"))
            if always and a in self.tables:
                cases = []
                for t in dict.fromkeys(self.tables[a]):
                    cases.append((t, self.label(t)))
                s2, t = self.tail(Var("g_", "u32"), a)
                return Switch(ctr, cases, s2 + [t])
            s2, t = self.tail(ctr, a)
            if always:
                st += s2
                return t
            return If(c, self.synth(s2, t, f"{a:08x}_tail"), self.fall(i))
        if o == "rfi":
            self.notes.append(f"rfi at {a:08x}: returns")
            return Ret(self.ret_expr())
        if o in ("tw", "twi") and i.to == 31:
            self.notes.append(f"trap at {a:08x}: ends the function")
            return Ret(self.ret_expr())
        st += self.lift(i)
        return None
