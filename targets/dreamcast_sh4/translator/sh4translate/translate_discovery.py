"""SH-4 FunctionTranslator methods, Discovery."""
from __future__ import annotations

from .translate_model import (
    R, TranslateError, U32, call_widths, dataclasses, def_table, disasm, extent_table, fold_p0,
    loaded_table, sled_table, wide_const, width_table, writes
)


class Discovery:
    # ---------------------------------------------------------------------------------------------- discovery
    def local(self, a):
        if self.body is not None:
            return any(lo <= a <= hi for lo, hi in self.body) or any(lo <= a < hi for lo, hi in self.ranges)
        return a == self.entry or (a not in self.entries and self.img.has(a, 2))

    def halts_at(self, a):
        """The oracle's halting callee/loop: `bra .` with a nop in its slot (TcExit.halts)."""
        if not self.img.has(a, 4):
            return False
        i = self.img.insn(a)
        return i.op == "bra" and i.ea == a and self.img.insn(a + 2).op == "nop"

    def holds_entry_pr(self, a, reg):
        """reg at a (before the instruction) is certainly the function's own return address: a forward must-analysis from the entry, where
        PR holds it; `sts pr,rN`, `lds rN,pr` and register moves carry it, and a call (it sets PR) or any other write ends it. A callee
        returns to one of the body's PR targets with everything but r0 and fr0 as it left them (DP's mocked callee)."""
        if self._entry_pr is None:
            def step(e, i):
                o, n, m = i.op, R(i.n), R(i.m)
                if o == "sts" and i.imm == 2:
                    return e | {n} if "pr" in e else e - {n}
                if o == "lds" and i.imm == 2:
                    return e | {"pr"} if m in e else e - {"pr"}
                if o == "mov":
                    return e | {n} if m in e else e - {n}
                e = e - set(writes(i))
                return e - {"pr"} if o in ("bsr", "bsrf", "jsr") else e

            def node(e, x):
                i = self.insns[x]
                e = step(e, i)
                return step(e, self.insns[x + 2]) if i.delayed and x + 2 in self.insns else e
            ein = {self.entry: frozenset({"pr"})}
            work = [self.entry]
            while work:
                x = work.pop()
                out = frozenset(node(set(ein[x]), x))
                nxt = list(self.succ.get(x, ())) or sorted(self.pr_targets)
                for y in nxt:
                    if y not in self.insns:
                        continue
                    v = out if y not in ein else ein[y] & out
                    if v != ein.get(y):
                        ein[y] = v
                        work.append(y)
            self._entry_pr = ein
        return reg in self._entry_pr.get(a, ())

    def call_returns(self):
        """The return addresses of this body's own calls that PR may still hold at its rts: a forward may-analysis of
        PR from the entry, where it holds the caller's address. A call leaves its return address there; `lds.l @Rm+,pr`
        gives the caller's back (the saved PR, as everywhere in this translator); `lds Rm,pr` a pr_targets address. The
        SH-4 returns from rts to PR: into this body when it holds one of these. A tail call (a jump to another
        function, running on into one) is not a leave here and tests only pr_lds (translate): its callee returns to
        the PR the callee itself holds at its rts, never known to be an earlier call's stale return (Crazy Taxi
        8c051ee4 runs on into 8c052124, which pops this body's saved PR and returns past it: dispatching on the stale
        0x8c0520b0 looped it back into itself)."""
        ENTRY = -1
        val = {self.entry: frozenset({ENTRY})}
        work = [self.entry]

        def out(x, v):
            i = self.insns[x]
            for y in [i] + ([self.insns[x + 2]] if i.delayed and x + 2 in self.insns else []):
                if y.op == "lds.l" and y.imm == 2:
                    v = frozenset({ENTRY})
                elif y.op == "lds" and y.imm == 2:
                    c = self.reg_const(x, R(y.m))
                    v = frozenset({c if c is not None else ENTRY})  # (a value from elsewhere: no call's here)
            return frozenset({x + 4}) if i.op in ("bsr", "bsrf", "jsr", "bsrl") else v

        leaves = set()
        while work:
            x = work.pop()
            v = out(x, val[x])
            i = self.insns[x]
            nxt = list(self.succ.get(x, ()))
            if i.op == "rts":
                leaves |= {c for c in v if c != ENTRY and self.local(c)}
                nxt += [c for c in v if c != ENTRY and self.local(c)]
            for y in nxt:
                if y not in self.insns:
                    continue
                w = v | val.get(y, frozenset())
                if w != val.get(y):
                    val[y] = w
                    work.append(y)
        return leaves

    @staticmethod
    def _targets(d):
        return [d[1]] if d[0] == "const" else list(d[1])

    def discover(self):
        """Traverse from the entry. Computed transfers (jsr/bsrf/jmp/braf) are decided from the instructions of their
        own block (a constant target, or a bounded table), which depends on where blocks start: traverse again until
        the decisions made during the traversal are the ones the final block layout gives."""
        decided = {}
        for _ in range(8):
            self._traverse(decided)
            final = {a: self._decide(a) for a in self.primary
                     if self.insns[a].op in ("jsr", "bsrf", "jmp", "braf") or a in self.dec_used}
            if final == self.dec_used:
                self.switches = {a: list(d[1]) for a, d in final.items() if d and d[0] == "table"}
                return
            decided = final
        raise TranslateError("computed jumps do not settle")

    def _decide(self, a):
        i = self.insns[a]
        op = self.jsr_local.get(a, i.op)  # (a call into the body, now a bsrl: decided as the call it was)
        c = wide_const(self, a, R(i.m))
        if c is not None:
            return ("const", fold_p0((c + a + 4) & U32 if op in ("bsrf", "braf") else c))
        if i.op in ("jmp", "braf"):
            t = self.resolve_table(a)
            if t:
                return ("table", tuple(fold_p0(x) for x in t))
            t = (width_table(self, a) or sled_table(self, a) if i.op == "braf" else loaded_table(self, a)) or def_table(self, a) \
                or extent_table(self, a)
            if t:
                return ("table", t)
        return None

    def _widths(self):
        """{address: (w, tz) per r0..r15 before it} over the paths width_table follows (context-sensitive returns)."""
        top = (32, 0)
        memo, at = {}, {}

        def join(x, y):
            return tuple((max(p[0], q[0]), min(p[1], q[1])) for p, q in zip(x, y))

        def step(st, x):
            st = list(st)
            o, n, m = x.op, x.n, x.m
            if o == "mov#":
                v = x.imm & U32
                st[n] = (v.bit_length(), (v & -v).bit_length() - 1 if v else 32) if v < 0x80 else top
            elif o == "mov":
                st[n] = st[m]
            elif o in ("and#", "and"):
                v = x.imm & 0xFF
                s = 0 if o == "and#" else n
                q = (v.bit_length(), (v & -v).bit_length() - 1 if v else 32) if o == "and#" else st[m]
                st[s] = (min(st[s][0], q[0]), max(st[s][1], q[1]))
            elif o in ("or#", "or", "xor#", "xor"):
                v = x.imm & 0xFF
                s = 0 if o.endswith("#") else n
                q = (v.bit_length(), (v & -v).bit_length() - 1 if v else 32) if o.endswith("#") else st[m]
                st[s] = (max(st[s][0], q[0]), min(st[s][1], q[1]))
            elif o in ("shll", "shll2", "shll8", "shll16", "shlr", "shlr2", "shlr8", "shlr16"):
                k = int(o[4:] or 1)
                w, z = st[n]
                if o.startswith("shll"):
                    st[n] = (w + k, min(z + k, 32)) if w + k <= 32 else (32, min(z + k, 32))
                else:
                    st[n] = (max(w - k, 0), max(z - k, 0) if z < 32 else 32)
            elif o == "rotcl":
                st[n] = (min(st[n][0] + 1, 32), 0)
            elif o == "movt":
                st[n] = (1, 0)
            elif o in ("extu.b", "extu.w"):
                st[n] = (min(st[m][0], 8 if o == "extu.b" else 16), st[m][1])
            else:
                for r in writes(x):
                    if r[0] == "r" and r[1:].isdigit():
                        st[int(r[1:])] = top
            return tuple(st)

        def run(entry, st0, depth):
            key = (entry, st0)
            if key in memo:
                return memo[key]
            memo[key] = None    # (a recursion returns nothing)
            if depth > 16:
                return None
            ins = {entry: st0}
            work, out = [entry], None
            while work:
                x = work.pop()
                if not self.local(x) or not self.img.has(x, 2):
                    continue
                s_in = ins[x]
                at[x] = s_in if x not in at else join(at[x], s_in)
                i = self.img.insn(x)
                slot = self.img.insn(x + 2) if i.delayed else None
                s = step(s_in, slot) if slot is not None else s_in
                nxt = []
                if i.op == "rts":
                    out = s if out is None else join(out, s)
                elif i.op == "bsr" and self.local(i.ea) and i.ea != self.entry:
                    r = run(i.ea, s, depth + 1)
                    if r is not None:
                        nxt = [(x + 4, r)]
                elif i.op in ("bsr", "bsrf", "jsr"):
                    nxt = [(x + 4, call_widths(self, x, s))]
                elif i.op in ("braf", "jmp"):
                    d = self.dec_used.get(x)
                    nxt = [(t, s) for t in (d[1] if d and d[0] == "table" else ())]
                elif i.op == "bra":
                    nxt = [(i.ea, s)]
                elif i.op in ("bt", "bf", "bt/s", "bf/s"):
                    nxt = [(x + (4 if slot else 2), s), (i.ea, s)]
                elif i.op not in ("rte", "illegal", "sleep"):
                    nxt = [(x + 2, step(s, i))]
                for y, sy in nxt:
                    old = ins.get(y)
                    new = sy if old is None else join(old, sy)
                    if new != old:
                        ins[y] = new
                        work.append(y)
            memo[key] = out
            return out

        run(self.entry, (top,) * 16, 0)
        return at

    def reg_const(self, a, reg):
        v = self.symexec(self.block_start(a), a)[reg]
        return v[1] if v[0] == "c" else None

    def _traverse(self, decided):
        self.insns, self.primary, self.slots, self.leaders = {}, set(), set(), {self.entry}
        self.dec_used = {}
        self.succ = {}
        self.fall_out = {}
        self.pr_targets = set()
        self.pr_lds = set()     # (translate: the pr_targets a tail call tests)
        self._entry_pr = None
        pr_back = []            # `lds Rm,pr` of a register, looked at once the flow is known
        self.local_calls = set()
        self.jsr_local = {}
        work, seen = [self.entry], set()
        while work:
            a = work.pop()
            if a in seen:
                continue
            seen.add(a)
            if not self.local(a):
                raise TranslateError(f"flow reaches {a:08x} outside the body")
            i = self.img.insn(a)
            if i.op == "bsr" and self.local(i.ea) and i.ea != self.entry:
                # a bsr into the body: a local subroutine of hand-written asm (core/asm_modules.py), which DP's
                # oracle runs as part of the function. It sets PR and jumps; its rts returns through PR to a + 4.
                i = dataclasses.replace(i, op="bsrl")
                self.local_calls.add(a)
            self.insns[a] = i
            self.primary.add(a)
            succ = []
            if i.op in ("illegal", "sleep", "rte"):
                raise TranslateError(f"unsupported instruction at {a:08x}: {disasm(i)}")
            if i.delayed:
                s = self.img.insn(a + 2)
                if s.delayed or s.op in ("bt", "bf", "trapa", "illegal"):
                    raise TranslateError(f"slot-illegal instruction at {a + 2:08x}: {disasm(s)}")
                self.insns[a + 2] = s
                self.slots.add(a + 2)
            if i.op in ("jsr", "bsrf", "jmp", "braf"):
                d = decided[a] if a in decided else self._decide(a)
                self.dec_used[a] = d
                if i.op in ("jsr", "bsrf") and d and d[0] == "const" and self.local(d[1]) and d[1] != self.entry \
                        and not self.halts_at(d[1]):
                    # a jsr/bsrf of a constant inside the body (a shared tail the packet lists as its own code): DP's
                    # oracle runs it there (TcOracle.entersCallee: leaving the body is a call, entering it is not),
                    # so it is a local subroutine, as a bsr into the body is
                    self.jsr_local[a] = i.op
                    i = self.insns[a] = dataclasses.replace(i, op="bsrl", ea=d[1])
                    self.local_calls.add(a)
            if i.delayed and self.insns[a + 2].op == "lds" and self.insns[a + 2].imm == 2 and not (
                    i.op == "bra" and not self.local(i.ea)):
                # (in the slot of a tail jump PR is restored for the callee to return with: the function's own return
                # address, as with `lds.l @r15+,pr`)
                raise TranslateError(f"lds Rm,pr in a delay slot at {a + 2:08x}")
            if i.delayed and self.insns[a + 2].op == "lds" and self.insns[a + 2].imm == 2:
                # the tail jump's callee returns to the PR set here: into this body when it is one of its addresses
                v = self.reg_const(a, R(self.insns[a + 2].m))
                if v is not None and self.local(v) and v not in self.pr_targets:
                    self.pr_targets.add(v)
                    self.leaders.add(v)
                    work.append(v)
            if i.op == "lds" and i.imm == 2:
                # PR redirected: a later return (rts, or a callee's return after a tail call) goes to this address
                v = self.reg_const(a, R(i.m))
                if v is None:
                    pr_back.append((a, R(i.m)))
                elif not self.local(v):
                    raise TranslateError(f"lds Rm,pr at {a:08x}: PR set to {v:08x}, outside the body")
                elif v not in self.pr_targets:
                    self.pr_targets.add(v)
                    self.leaders.add(v)
                    work.append(v)
            if i.op in ("bt", "bf"):
                succ = [a + 2] + ([i.ea] if self.local(i.ea) else [])
                self.leaders.add(a + 2)
                if self.local(i.ea):
                    self.leaders.add(i.ea)
            elif i.op in ("bt/s", "bf/s"):
                succ = [a + 4] + ([i.ea] if self.local(i.ea) else [])
                self.leaders.add(a + 4)
                if self.local(i.ea):
                    self.leaders.add(i.ea)
            elif i.op == "bra":
                if i.ea == a and self.insns[a + 2].op == "nop":
                    pass  # bra . : halt
                elif self.local(i.ea):
                    succ = [i.ea]
                    self.leaders.add(i.ea)
            elif i.op == "bsrl":
                succ = [i.ea]
                self.leaders.add(i.ea)
                if a + 4 not in self.pr_targets:
                    self.pr_targets.add(a + 4)
                    self.leaders.add(a + 4)
                    work.append(a + 4)
            elif i.op in ("bsr", "bsrf", "jsr"):
                tgt = i.ea if i.op == "bsr" else (d[1] if d and d[0] == "const" else None)
                if not (tgt is not None and self.halts_at(tgt)):
                    succ = [a + 4]
                    self.leaders.add(a + 4)
            elif i.op in ("braf", "jmp"):
                tg = [d[1]] if d and d[0] == "const" else list(d[1]) if d else []
                for x in tg:
                    if self.local(x):
                        succ.append(x)
                        self.leaders.add(x)
            elif i.op == "rts":
                pass
            else:
                succ = [a + 2]
            # running on into another function's entry leaves the body there: for DP's oracle that is a call of
            # that function (TcOracle.entersCallee), so it becomes a tail call, as a jump to an entry does
            out = [x for x in succ if not self.local(x) and x in self.entries]
            if out:
                self.fall_out[a] = out[0]
                succ = [x for x in succ if x not in out]
            self.succ[a] = succ
            work.extend(succ)
        for a, reg in pr_back:  # the function's own return address kept in a register over a call is only put back
            if not self.holds_entry_pr(a, reg):
                raise TranslateError(f"lds Rm,pr at {a:08x}: PR set to a computed value")
        for a in list(self.leaders):  # a branch into a delay slot: that slot also runs as an instruction of its own
            if a in self.slots and a not in self.primary:
                raise TranslateError(f"branch into the delay slot at {a:08x}")
