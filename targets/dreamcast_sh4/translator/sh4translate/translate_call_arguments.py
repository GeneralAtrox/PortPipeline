"""SH-4 FunctionTranslator methods, CallArguments."""
from __future__ import annotations

from .translate_model import (
    ARG_REGS, F, Insn, R, SPIN_GOTO, arith_in, fpu_writes, h, math, writes
)


class CallArguments:
    # ---------------------------------------------------------------------------------------------- emission
    def use(self, *names):
        self.used.update(names)

    def cv(self, kind, addr):
        """A coverage counter statement (instrumented builds only)."""
        self.cov.append({"kind": kind, "addr": f"{addr:08x}"})
        return f"CV({len(self.cov) - 1});"

    def cond_goto(self, cond, a, target_lines):
        """`if (cond) <taken>` with the taken lines, and the not-taken counter after it when instrumenting. A branch
        back that repeats one of the project's wait loops (self.spin) halts there when taken: tc_spin()."""
        m = SPIN_GOTO.match(target_lines[0]) if len(target_lines) == 1 else None
        if m and any(lo <= int(m.group(1), 16) <= a <= hi for lo, hi in self.spin):
            return [f"if ({cond}) tc_spin();"] + self._cond_goto(cond, a, target_lines)
        return self._cond_goto(cond, a, target_lines)

    def _cond_goto(self, cond, a, target_lines):
        if not self.instrument:
            if len(target_lines) == 1:
                return [f"if ({cond}) {target_lines[0]}"]
            return [f"if ({cond}) {{"] + ["    " + x for x in target_lines] + ["}"]
        return ([f"if ({cond}) {{", "    " + self.cv("taken", a)] + ["    " + x for x in target_lines] + ["}"] +
                [self.cv("fallthrough", a)])

    def label(self, a):
        self.labels_used.add(a)
        return f"L_{a:08x}"

    def pool_written(self, i: Insn):
        """A PC-relative load (mov.w/mov.l @(disp,PC)) of a pool word the program writes at run time."""
        return any(i.ea + k in self.written for k in range(4 if i.op == "mov.l@pc" else 2))

    def mem_ld(self, size, addr, const):
        if size == 4 and const is not None and const in self.sig.hw_reads:
            return f"tc_hw_read32({h(const)})"
        return {1: f"(u32)(s32)(s8)rd8({addr})", 2: f"(u32)(s32)(s16)rd16({addr})", 4: f"rd32({addr})"}[size]

    def mem_st(self, size, addr, val, const):
        if const is not None and const in self.sig.hw_writes and size in (2, 4):
            return f"tc_hw_write{16 if size == 2 else 32}({h(const)}, {'(u16)' if size == 2 else ''}{val});"
        return {1: f"wr8({addr}, (u8){val});", 2: f"wr16({addr}, (u16){val});", 4: f"wr32({addr}, {val});"}[size]

    ALL_ARGS = ("r4", "r5", "r6", "r7", "fr4", "fr5", "fr6", "fr7", "fr8", "fr9", "fr10", "fr11",
                "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7", "r0", "r1", "r2", "r3")

    def call_args(self, target_expr):
        """The TcArgs block's field assignments for a call, as the agents' C writes them (DP's draft step reads the arguments from these
        statements right before tc_call). A callee DP's meta lists gets the registers DP compares at the call to it (the rest stay 0); any
        other call gets them all: r4..r7, the 8 stack words at r15 and r0..r3. A computed target gets what any callee the original was
        seen calling takes, and every argument register the function set since its entry or last call (set_args): the target may be one
        meta does not list, which takes those. A stack word the callee takes is read into arg_sK first (a field's value must be free of
        calls for the draft step). The port form (sp_input) gives every call them all: its C runs the callee for real, which reads its
        arguments whether DP compares them or not."""
        cal = self.sig.callees
        if cal is None or self.sp_input:
            regs = set(self.ALL_ARGS)
        elif target_expr.startswith("0x"):
            regs = set(cal.get(int(target_expr[:-1], 16), self.ALL_ARGS))
        else:
            # (meta lists no callee at all: still only what the function set, all the oracle's CA line holds)
            regs = set().union(*cal.values()) | self.set_args(self.cur)
        listed = cal is not None and target_expr.startswith("0x") and int(target_expr[:-1], 16) in cal
        if cal is not None:
            # an address in the function's own frame goes along even where DP does not compare it (its R12 rule):
            # the callee may read or fill the local there. So does an r_out rK: the runtime's rK after the call is
            # the TcArgs one, a callee's output (TcOut) added; an exported rK reaches the exit that way too
            regs |= (self.frame_regs(self.cur) | self.sig.r_out) & {"r4", "r5", "r6", "r7"}
        self.call_reads.setdefault(self.cur, set()).update(r for r in regs if not r.startswith("s"))
        if self.sp_input:
            self.call_reads[self.cur].difference_update(f"fr{k}" for k in range(4, 12))
        pre, L = [], []
        for k in range(4):
            if f"r{4 + k}" in regs:
                L.append(f"a.r[{k}] = r{4 + k};")
                self.use(f"r{4 + k}")
        for k in range(8):
            if f"fr{4 + k}" in regs:
                if self.sp_input:
                    L.append(f"a.fr[{k}] = sh4_fr({4 + k});")
                else:
                    L.append(f"a.fr[{k}] = fr{4 + k};")
                    self.use(f"fr{4 + k}")
        for k in range(8):
            if f"s{k}" in regs:
                self.use("r15")
                if not listed:
                    L.append(f"a.s[{k}] = rd32({'r15' if k == 0 else f'r15 + {4 * k}u'});")
                else:
                    pre.append(f"arg_s{k} = rd32({'r15' if k == 0 else f'r15 + {4 * k}u'});")
                    L.append(f"a.s[{k}] = arg_s{k};")
        for k in range(4):
            if f"r{k}" in regs:
                L.append(f"a.rlo[{k}] = r{k};")
                self.use(f"r{k}")
        return pre + L

    def entry_args(self):
        """r4..r7 that no parameter names but a callee DP's meta lists takes, or a call emitted hands on (call_reads: an
        unlisted callee gets them all): the original hands it the caller's value (Dynamite Cop 8c0b0aa0 passes its entry
        r7 to 8c0b0f40; Tech Romancer 8c06d0e0 falls into 8c06d0e2), which the runtime holds at entry (the vector's R)."""
        took = {r for regs in [*(self.sig.callees or {}).values(), *self.call_reads.values()] for r in regs}
        return took & {"r4", "r5", "r6", "r7"} - {st for _, _, st in self.sig.params}

    def frame_regs(self, a):
        """The registers that may hold an address in the function's own stack frame (r15 plus or minus something) right before the call at
        a takes its arguments (after its delay slot): a forward may-analysis over the body from the entry, where r15 is one."""
        if self._frame_in is None:
            def step(f, i):
                o, n, m = i.op, R(i.n), R(i.m)
                if o == "mov":
                    return f | {n} if m in f else f - {n}
                if o == "add":
                    return f | {n} if m in f or n in f else f
                if o == "sub":      # (r15 less a size: an area made on the stack; two frame addresses: a distance)
                    return f if n in f and m not in f else f - {n}
                if o == "add#" or o.endswith("@-_st") or o in ("sts.l", "stc.l", "lds.l", "ldc.l", "mac.l", "mac.w"):
                    return f    # the pointer moves along its frame
                if o.endswith("@+_ld"):
                    return (f - {n}) | ({m} & f if m != n else set())
                return f - set(writes(i))

            def node(f, a):
                i = self.insns[a]
                f = step(f, i)
                return step(f, self.insns[a + 2]) if i.delayed and a + 2 in self.insns else f
            fin = {self.entry: frozenset({"r15"})}
            work = [self.entry]
            while work:
                x = work.pop()
                out = frozenset(node(set(fin[x]), x))
                back = [x + 4] if self.insns[x].op in ("bsr", "bsrf", "jsr", "bsrl") and x + 4 in self.pr_targets else []
                for y in [*self.succ.get(x, ()), *back]:    # (a call into the body comes back: MvC2 8c1a3de8)
                    if y in self.insns and not out <= fin.get(y, frozenset()):
                        fin[y] = fin.get(y, frozenset()) | out
                        work.append(y)
            self._frame_in = fin
            self._frame_step = node
        return set(self._frame_step(set(self._frame_in.get(a, ())), a))

    def set_args(self, a):
        """The argument registers (r4..r7, fr4..fr11) the function may have set since its entry (its parameters) or its last call, right
        before the call at a takes its arguments (after its delay slot): a forward may-analysis. At a call DP's meta does not list, these
        are what the original hands over and what DP's judge compares (the oracle's CA: TcTrack); a callee leaves them undefined."""
        if self._set_in is None:
            def step(f, i):
                return f | (set(writes(i)) & ARG_REGS)

            def node(f, a):
                i = self.insns[a]
                f = step(f, i)
                return step(f, self.insns[a + 2]) if i.delayed and a + 2 in self.insns else f
            par = set()
            for _, _, st in self.sig.params:    # (drN and fvN are two and four float registers, as TcTrack splits)
                st = st.lower()
                k = int(st[2:]) if st[:2] in ("dr", "fv") and st[2:].isdigit() else None
                par |= {st} if k is None else {F(k + j) for j in range(2 if st[:2] == "dr" else 4)}
            fin = {self.entry: frozenset(par & ARG_REGS)}
            fin.update({x: ARG_REGS for x in self.pr_targets})     # a return into the body: from anywhere
            work = list(fin)
            while work:
                x = work.pop()
                out = frozenset() if self.insns[x].op in ("bsr", "bsrf", "jsr") else frozenset(node(set(fin[x]), x))
                for y in self.succ.get(x, ()):
                    if y in self.insns and (y not in fin or not out <= fin[y]):     # (after a call: empty)
                        fin[y] = fin.get(y, frozenset()) | out
                        work.append(y)
            self._set_in = fin
            self._set_step = node
        return set(self._set_step(set(self._set_in.get(a, ())), a)) & ARG_REGS

    def float_idents(self, a):
        """{float register: the identity constants (1.0, -1.0, 0.0, -0.0) it may hold} right before the instruction at a (a delay slot
        included): a forward may-analysis from fldi0/fldi1 through fmov, fneg, fabs and arithmetic on such constants. A C compiler that
        sees one of them in `x * 1.0f` (x / 1.0f, x - 0.0f, x + -0.0f) drops the operation as exact, and with it the SH-4's DN flush of a
        denormal x (the runner's SSE DAZ acts only on an operation that runs): emit_fpu flushes x itself there."""
        if self._ident_in is None:
            vals = {"1": 1.0, "-1": -1.0, "0": 0.0, "-0": -0.0}

            def name(v):
                if v == 0.0:
                    return "-0" if math.copysign(1.0, v) < 0 else "0"
                return {1.0: "1", -1.0: "-1"}.get(v)

            def step(f, i):
                o, fn, fm = i.op, F(i.n), F(i.m)
                if o in ("fldi0", "fldi1"):
                    return {**f, fn: {"0" if o == "fldi0" else "1"}}
                if o == "fneg" and fn in f:
                    return {**f, fn: {name(-vals[v]) for v in f[fn]}}
                if o == "fabs" and fn in f:
                    return {**f, fn: {name(abs(vals[v])) for v in f[fn]}}
                if o == "fmov":
                    g = {k: v for k, v in f.items() if k != fn}
                    return {**g, fn: f[fm]} if fm in f else g
                ops = {"fadd": lambda x, y: x + y, "fsub": lambda x, y: x - y, "fmul": lambda x, y: x * y,
                       "fdiv": lambda x, y: x / y if y else None}
                if o in ops and fn in f and fm in f:
                    r = {name(z) for x in f[fn] for y in f[fm] if (z := ops[o](vals[x], vals[y])) is not None}
                    r.discard(None)
                    g = {k: v for k, v in f.items() if k != fn}
                    return {**g, fn: r} if r else g
                w = fpu_writes(i)
                return {k: v for k, v in f.items() if k not in (w or ())}

            def node(f, a):
                i = self.insns[a]
                slot = self.insns.get(a + 2) if i.delayed else None
                if i.op in ("bsr", "bsrf", "jsr"):
                    f = step(f, slot) if slot else f
                    return {k: v for k, v in f.items() if k != "fr0"}  # a callee hands back fr0 only
                f = step(f, i)
                return step(f, slot) if slot else f

            def join(x, y):
                return {k: x.get(k, set()) | y.get(k, set()) for k in set(x) | set(y)}
            fin = {self.entry: {}}
            work = [self.entry]
            while work:
                x = work.pop()
                out = node(fin[x], x)
                for y in self.succ.get(x, ()):
                    if y not in self.insns:
                        continue
                    old = fin.get(y)
                    new = out if old is None else join(old, out)
                    if new != old:
                        fin[y] = new
                        work.append(y)
            self._ident_in = fin
            self._ident_step = step
        if a in self._ident_in:
            return self._ident_in[a]
        if a - 2 in self._ident_in and a - 2 in self.insns and self.insns[a - 2].delayed:
            return self._ident_step(self._ident_in[a - 2], self.insns[a - 2])
        return {}

    def float_arith(self, a):
        """The float registers that hold an arithmetic result on every path to the instruction at a (framestore)."""
        return arith_in(self, a)
