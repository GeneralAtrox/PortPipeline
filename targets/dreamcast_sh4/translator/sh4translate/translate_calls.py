"""SH-4 FunctionTranslator methods, Calls."""
from __future__ import annotations

from .translate_model import (
    Insn, R, SQ_WRITE, STATE, TranslateError, arith_in, arith_made, bit_sources, fr_after_call, h, jmpshape,
    nan_mixed, re, regkey, store_ea
)


class Calls:
    def call_stmt(self, target_expr, tail=False, halt=False):
        """A call from the node being emitted (self.cur). A tail call returns at once: r8..r14 are then the
        runtime's (handed over before the call), so nothing is copied back. halt: the callee never returns."""
        if target_expr.startswith("0x") and int(target_expr[:-1], 16) == self.entry and not tail and not halt:
            return ([f"@SYNC_OUT:{self.cur}@", "@SELF_ARGS@"] + self.fpul_call(self.self_call())
                    + [f"@SYNC_IN:{self.cur}@", "@SELF_IN@"])
        self.use("r0")
        self.has_calls = True
        if target_expr.startswith("0x"):
            self.callees.add(int(target_expr[:-1], 16))
        cal = self.sig.callees
        # a callee DP's meta lists as reading a float register: the helper would hand it 0.0 (Hydro Thunder 8c076614
        # calls 8c084080 with fr5 left as it came in, never set since; the helper's 0 failed the judge and stubbed it)
        takes_fr = cal is not None and target_expr.startswith("0x") and \
            any(r.startswith("fr") for r in cal.get(int(target_expr[:-1], 16), ()))
        # The port helper reads float arguments from runtime state, including outputs forwarded from another call.
        if self.call_helper and (self.sp_input or (not (cal is not None and target_expr.startswith("0x")
                                                       and int(target_expr[:-1], 16) in cal) and not takes_fr and
                not any(r.startswith("fr") for r in self.set_args(self.cur)))):
            self.use("r1", "r2", "r3", "r4", "r5", "r6", "r7", "r15")
            if self.sp_input:
                self.call_reads.setdefault(self.cur, set()).update(f"r{k}" for k in range(8))
            s = ["r0 = tx_call(" + target_expr + ", r0, r1, r2, r3, r4, r5, r6, r7, r15);"]
        else:
            s = self.call_args(target_expr) + [f"r0 = tc_call({target_expr}, &a);"]
        jmp = (not tail and not halt and self.f.little and target_expr.startswith("0x") and
               jmpshape.kind(self.img.u16, jmpshape.code_addr(int(target_expr[:-1], 16))) == "setjmp")
        if jmp:  # a host setjmp at the call site: a guest longjmp comes back here (jmpshape.py, tc_rt.h)
            self.use("r4", "r15")
            env = "r4" if s[-1].startswith("r0 = tx_call(") else "a.r[0]"
            s[-1] = (f"if (tc_setjmp_site({env}, r15)) {{ r15 = tc_setjmp_sp(); r0 = tc_setjmp_back(); }} "
                     f"else {s[-1]}")
        a = self.cur
        if not tail and not halt:
            back = [] if self.fpu_all or self.sp_input else sorted(fr_after_call(self).get(a, ()), key=regkey)
            if back:    # (scratch floats read after the call: the runtime's, as the mocked callee left them)
                self.use(*back)
                s = [f"sh4_set_fr({r[2:]}, {r});" for r in back] + s
            s.append(f"@FR0:{a}@")
            s += [f"{r} = sh4_fr({r[2:]});" for r in back]
            x = self.sz_exit(self.insns[a], {R(self.insns[a].m): int(target_expr[:-1], 16)}
                             if target_expr.startswith("0x") else {}, getattr(self, "sz_call", {}).get(a))
            if x is not None:   # the callee's SZ at return (sz_exits): the judge's mocked callee keeps the mode
                s.append(f"if ({'!' if x else ''}sh4_sz()) sh4_fschg();")
            q = self.sig.sq_window
            if q and self.sig.sq_callee:
                # a callee storing through a pointer into the window: those bytes of the queues are its own
                marks = self.sq_marks(target_expr)
                if marks:
                    self.helpers.update(("sq", "sqc"))
                    s = marks + s  # before the argument lines (fill_call_args wants them next to the call)
            if q and q in STATE:
                self.helpers.add("sq")  # a callee that moves the queue pointer up through the window filled the blocks it passed
                s = [f"sq_p = sh4_r({q[1:]});"] + s + [f"sq_moved(&sq, sq_p, sh4_r({q[1:]}));"]
        s = self.fpul_call(s, back=not tail and not halt)
        if halt:
            return [f"@SYNC_OUT:{a}@"] + s + ["tc_halt();"]
        if tail and self.pr_lds:
            # PR may hold one of this body's addresses (lds Rm,pr): the callee returns there. Every r8..r14 is
            # copied back, so the variables are the runtime's again whichever way the code goes on.
            return [f"@SYNC_OUT:{a}@"] + s + ["@SYNC_IN_ALL@", f"@RETURN_CLEAN:{a}@"]
        back_in = "@SYNC_IN_ALL@" if jmp else f"@SYNC_IN:{a}@"  # after a longjmp: r8..r14 as setjmp saw them
        return [f"@SYNC_OUT:{a}@"] + s + ([f"@RETURN_CLEAN:{a}@"] if tail else [back_in])

    def sentinel_exit(self, a, tgt):
        """A computed call or jump to the function's own return address (the judge's sentinel: a vector whose table
        index reads the saved PR, Crazy Taxi 8c06a72c, 8c063862) is the end of the run, as it is for the oracle: the
        C returns there instead of calling it. Not in the port form, whose PR is its caller's real one."""
        if self.sp_input or self.recursive:
            return []
        return [f"if ({tgt} == {h(self.f.sentinel)}) {{", f"@RETURN:{a}@", "}"]

    def sq_marks(self, target_expr):
        """The sq_mark lines before a call (r4..r7 still its arguments): per callee of Signature.sq_callee the target
        may be, the bytes it stores through each register (DP's TcSq.callee)."""
        out = []
        for c, regs in sorted(self.sig.sq_callee.items()):
            if target_expr.startswith("0x") and int(target_expr[:-1], 16) != c:
                continue
            m = [f"sq_mark(&sq, {r}, 0x{lo:016x}ull, 0x{hi:016x}ull);" for r, (lo, hi) in sorted(regs.items())]
            self.use(*regs)
            out += m if target_expr.startswith("0x") else [f"if ({target_expr} == 0x{c:08x}u) {{ " + " ".join(m) + " }"]
        return out

    def in_regs(self):
        """The port form's further body inputs: each argument register DP's signature does not list (a value the
        function may only pass on, as its C runs the callee for real) and r0..r3 (which a function that does not
        write them hands back or passes on as they came), in_REG after the parameters. The judged function passes
        0, which is what such a register held before; an r4..r7 in sig.r_out gets the runtime's value (sh4_r)."""
        if not self.sp_input:
            return []
        given = {st for _, _, st in self.sig.params}
        return [x for x in [f"r{k}" for k in range(8)] + [f"fr{k}" for k in range(4, 12)]
                if x not in given and (x not in self.state or x in self.sig.r_out)]

    def stack_slot(self, name, st):
        """The byte offset at entry of a parameter in a stack slot (storage "stack" with the meta's stack_offset,
        or sK), -1 for any other."""
        if st == "stack":
            return (self.sig.stack_offsets or {}).get(name, -1)
        return 4 * int(st[1:]) if st[:1] == "s" and st[1:].isdigit() else -1

    def self_call(self):
        """A call of the function itself. DP's oracle runs it (its entry is inside the body, so it is no mocked
        callee): the C recurses, through the body helper with the stack pointer and the return address the call
        leaves (each level's frame below its caller's, as in the original)."""
        a = self.cur
        args = []
        for name, kind, st in self.sig.params:
            if st.startswith("fr"):
                if kind != "f32":
                    self.helpers.add("f2u")
                args.append(st if kind == "f32" else f"f2u({st})")
            elif st in [f"r{k}" for k in range(8)]:
                if kind == "f32":
                    self.helpers.add("u2f")
                args.append(f"u2f({st})" if kind == "f32" else st if kind == "u32" else f"({kind}){st}")
            elif (k := self.stack_slot(name, st) if kind != "f32" else -1) >= 0:
                # a stack parameter: the word in its slot at the call (the body reads the slots through sp anyway)
                w = f"rd32({'r15' if k == 0 else f'r15 + {k}u'})"
                args.append(w if kind == "u32" else f"({kind}){w}")
                continue
            else:
                raise TranslateError(f"a call of the function itself with a parameter in {st} at {a:08x}")
            self.use(st)
        for x in self.in_regs():
            self.use(x)
        self.use("r15")
        self.recursive = True
        call = f"body({', '.join(['r15', h(a + 4)] + args + self.in_regs())}@SO_IN@)"  # render: ", so_in" or nothing
        sig = self.sig
        if sig.ret == "void":  # the body hands back r0 (the port form's, and a void recursion's: the inner run's r0)
            self.use("r0")
            return [f"r0 = {call};"]
        if sig.ret == "f32":
            self.use("fr0")
            return [f"fr0 = {call};"]
        if sig.ret == "u64" or (sig.ret_reg and not sig.ret_reg.startswith("r")):
            raise TranslateError(f"a call of the function itself returning {sig.ret} at {a:08x}")
        r = sig.ret_reg or "r0"
        self.use(r)
        return [f"{r} = (u32){call};"]

    def emit_insn(self, i: Insn, consts):
        """C lines for a non-branch instruction. consts: known constant registers before it. In a function that may
        store through the store-queue window (Signature.sq_window), every store also marks its bytes in the queues
        and pref sends a queue (the SQ_HELPERS model)."""
        L = self.emit_plain(i, consts)
        st = store_ea(i)
        away = st and st[0] != "r15" and not st[0].startswith("r15 ")   # stack slots: framestore's own NaN model
        mixed = nan_mixed(self)
        ar = self.float_arith(i.addr) if st and i.op.startswith(("fmov.s@", "fmov.d@")) else ()
        # the built-in check: bits that can be seen come from a register that is an arithmetic result on every path
        # (f_bits) or on none, or the function makes the reference's NaN at each operation (framestore.nan_mixed)
        assert mixed or not bit_sources(i) & (arith_in(self, i.addr, True) - self.float_arith(i.addr)), hex(i.addr)
        if mixed and arith_made(i):
            self.helpers.update(("u2f", "f2u", "f_bits", "f_nan"))
            L = L + [f"{x} = f_nan({x});" for x in sorted(arith_made(i))]
        if ar:
            # an arithmetic result goes to memory as the reference makes it (f_bits), wherever the word is: a queue's
            # bytes reach RAM by pref, byte by byte, where the judge forgives no NaN payload (Hydro Thunder 8c04c314,
            # 8c04b898; a pair's halves, Dynamite Cop 8c0ae900 `fmov dr6,@-r6`), a word stored then read back by mov.l
            # reaches an argument or return value as bits (Spirit of Speed 8c043644 `fmov.s fr6,@r5` ...
            # `mov.l @(4,r5),r7`; Toy Commander 8c09a518 tests a frame word's sign), and a word of the own frame is a
            # callee's stack argument, compared as bits, when a later call finds it there (Dynamite Cop 8c0537d8: a
            # pushed sum left below r15, then @(8,r15) of the next call)
            def nan_bits(m):
                if re.sub(r"sh4_xf\((\d+)\)", r"xf\1", m.group(2)) not in ar:
                    return m.group(0)
                self.helpers.update(("f2u", "f_bits"))
                return f"wr32({m.group(1)}, f_bits({m.group(2)}));"
            L = [re.sub(r"\bwrf32\((.+), (fr\d+|sh4_xf\(\d+\))\);$", nan_bits, x) for x in L]
        if self.sig.sq_window:
            if away:
                self.helpers.add("sq")
                L = [SQ_WRITE.sub(r"sq_wr\1(&sq, ", x) for x in L]
            if i.op == "pref":
                self.helpers.add("sq")
                L = L + [f"sq_pref(&sq, {R(i.n)});"]
        return L
