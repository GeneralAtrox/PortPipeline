"""SH-4 FunctionTranslator methods, JumpTables."""
from __future__ import annotations

from .translate_model import (
    R, U32, fold_p0, in_const, table_unsigned, writes
)


class _St(dict):
    """symexec's state: registers, and the words of the stack frame by their offset from r15 at the start ("@d"). A
    word not stored since reads as its value at the start, ("x", "@d", 1, 0), unless a store may have reached it."""
    def __missing__(self, k):
        if not k.startswith("@") or self.get("@dirty"):
            return ("?",)
        d = int(k[1:])
        return ("?",) if any(abs(d - e) < 4 for e in self.get("@w", ())) else ("x", k, 1, 0)

    def store(self, ea, v):
        """A word store to ea (a symbolic address): the frame word, else every frame word unknown."""
        if ea[0] == "x" and ea[1] == "r15" and ea[2] == 1:
            d = ea[3]
            for e in [e for e in self.get("@w", ()) if abs(d - e) < 4 and e != d]:
                self[f"@{e}"] = ("?",)
            self["@w"] = self.get("@w", ()) + (d,)
            self[f"@{d}"] = v
        else:
            self["@dirty"] = True


class JumpTables:
    # ---------------------------------------------------------------------------------------------- jump tables
    def block_start(self, a):
        """The leader of the straight-line run holding a (walking back over primary instructions)."""
        while a not in self.leaders and (a - 2) in self.primary and not self.insns[a - 2].delayed and \
                self.insns[a - 2].op not in ("bt", "bf"):
            a -= 2
        return a

    def symexec(self, lo, hi, consts=False):
        """Symbolic values of the registers after running [lo, hi) straight-line: ('c', v) constant,
        ('x', reg, scale, add) affine in reg's value at lo, ('ld', size, base, reg, scale, add) a table load (then
        extra, an added constant, and mul, the entry's multiplier: entry * mul + extra). A word loaded from the stack
        frame is the frame word's value ("@d", _St), so a range check and a table index loaded apart from the same local
        are one value (V8 8c0b1d20: mov.l @(r0,r15),r0; cmp/hi; then mov.l @(r0,r15),r1 for the index). consts: lo is a
        block's start, and an r0 still as it was there may be the constant every edge brings (in_const)."""
        st = _St({R(k): ("x", R(k), 1, 0) for k in range(16)})

        def frame(p, q):    # the frame word at p + q, or None
            for x, y in ((p, q), (q, p)):
                if consts and x == ("x", "r0", 1, 0) and lo == self.block_start(lo):
                    x = in_const(self, lo, x)
                if x[0] == "c" and y[0] == "x" and y[1] == "r15" and y[2] == 1:
                    return st[f"@{(y[3] + x[1]) & U32 if (y[3] + x[1]) & U32 < 0x80000000 else (y[3] + x[1]) - (1 << 32)}"]
            return None
        a = lo
        while a < hi:
            i = self.img.insn(a)
            o, n, m = i.op, R(i.n), R(i.m)
            v = None
            if o == "mov#":
                st[n] = ("c", i.imm & U32)
            elif o in ("mov.l@pc", "mov.w@pc") and self.pool_written(i):
                st[n] = ("?",)
            elif o == "mov.l@pc":
                st[n] = ("c", self.img.u32(i.ea))
            elif o == "mov.w@pc":
                x = self.img.u16(i.ea)
                st[n] = ("c", (x - 0x10000 if x & 0x8000 else x) & U32)
            elif o == "mova":
                st["r0"] = ("c", i.ea)
            elif o == "mov":
                st[n] = st[m]
            elif o in ("shll", "shll2", "shll8", "shll16", "add#", "extu.b", "extu.w", "add"):
                x = st[n]
                k = {"shll": 2, "shll2": 4, "shll8": 256, "shll16": 65536}.get(o)
                if o in ("extu.b", "extu.w"):
                    x = st[m]  # range kept by the bound check
                    v = x
                elif k and x[0] == "x":
                    v = ("x", x[1], x[2] * k, x[3] * k)
                elif k and x[0] == "c":
                    v = ("c", (x[1] * k) & U32)
                elif k and x[0] == "ld":    # a table entry scaled before the jump (WinCE: extu.b; shll; braf)
                    v = x[:6] + ((x[6] if len(x) > 6 else 0) * k, (x[7] if len(x) > 7 else 1) * k)
                elif o == "add#" and x[0] in "xc":
                    v = (x[0], x[1], x[2], x[3] + i.imm) if x[0] == "x" else ("c", (x[1] + i.imm) & U32)
                elif o == "add":
                    y = st[m]
                    if x[0] == "c" and y[0] == "c":
                        v = ("c", (x[1] + y[1]) & U32)
                    elif x[0] == "c" and y[0] == "x":
                        v = ("x", y[1], y[2], y[3] + x[1])
                    elif x[0] == "x" and y[0] == "c":
                        v = ("x", x[1], x[2], x[3] + y[1])
                    elif x[0] == "x" and y[0] == "x" and x[1] == y[1]:
                        v = ("x", x[1], x[2] + y[2], x[3] + y[3])     # add r1,r1: GCC's index doubling
                    elif x[0] == "ld" and y[0] == "c":
                        v = x[:6] + ((x[6] if len(x) > 6 else 0) + y[1],) + x[7:]
                    elif x[0] == "c" and y[0] == "ld":
                        v = y[:6] + ((y[6] if len(y) > 6 else 0) + x[1],) + y[7:]
                st[n] = v or ("?",)
            elif o == "mov.l@r0_ld" and (w := frame(st["r0"], st[m])) is not None:
                st[n] = w
            elif o == "mov.l@disp_ld" and (w := frame(("c", i.imm), st[m])) is not None:
                st[n] = w
            elif o in ("mov.l@disp_st", "mov.l@r0_st"):
                b = st[n] if o == "mov.l@disp_st" else st["r0"]
                k = ("c", i.imm) if o == "mov.l@disp_st" else st[n]
                ea = (b[0], b[1], b[2], b[3] + k[1]) if b[0] == "x" and k[0] == "c" else \
                    (k[0], k[1], k[2], k[3] + b[1]) if k[0] == "x" and b[0] == "c" else ("?",)
                st.store(ea, st[m])
            elif o in ("mov.w@r0_ld", "mov.l@r0_ld", "mov.b@r0_ld", "mov.w@_ld", "mov.l@_ld"):
                size = {"b": 1, "w": 2, "l": 4}[o[4]]
                if o.endswith("@r0_ld"):
                    p, q = st["r0"], st[m]
                    if p[0] == "x" and q[0] == "c":
                        p, q = q, p
                    v = ("ld", size, p[1], q[1], q[2], q[3]) if p[0] == "c" and q[0] == "x" else None
                else:
                    p = st[m]
                    v = ("ld", size, 0, p[1], p[2], p[3]) if p[0] == "x" else None
                st[n] = v or ("?",)
            elif o.endswith(("@-_st", "@+_ld")) or o in ("sts.l", "stc.l"):
                # a push or pop moves its pointer by the size it moved (so r15 stays known across pushes)
                o = self.insns[a].op if a in self.insns else o
                k = 8 if o.startswith("fmov.d") else {"b": 1, "w": 2}.get(o[4:5] if o.startswith("mov.") else "", 4)
                p = n if o.endswith("@-_st") or o in ("sts.l", "stc.l") else m
                x = st[p]
                for w in writes(i):
                    if w in st:
                        st[w] = ("?",)
                if o.endswith("@-_st") or o in ("sts.l", "stc.l"):
                    st["@dirty"] = True    # (a push below the frame words: kept simple)
                if not o.endswith("@+_ld") or p != n:
                    d = -k if p == n else k
                    st[p] = (x[0], x[1], x[2], x[3] + d) if x[0] == "x" else \
                        ("c", (x[1] + d) & U32) if x[0] == "c" else ("?",)
            else:
                if o.endswith("_st") or o in ("tas.b", "movca.l", "and.b@gbr", "or.b@gbr", "xor.b@gbr"):
                    st["@dirty"] = True
                for w in writes(i):
                    if w in st:
                        st[w] = ("?",)
            a += 2
        return st

    def bound(self, blk, reg):
        """(N, mul, off): reg at blk is mul * v + off for a value v the unsigned range check that guards the block
        bounds to v < N (reg itself, or a copy or a doubling of it in the branch's delay slot). reg may be a frame word
        ("@d"). A branch whose own run sets no T (a loop's back edge enters at the branch: V8 8c0bcf60, `bra 8c0bd07c;
        cmp/hi r1,r11` and a fall into it after `cmp/hi r1,r11`) takes the compare that ends every edge into it, when
        they all give the same bound."""
        preds = []
        for a in self.primary:
            i = self.insns[a]
            if i.op in ("bt", "bf") and (i.ea == blk or a + 2 == blk):
                preds.append((a, i, i.ea == blk, a + 2 == blk))
            if i.op in ("bt/s", "bf/s") and (i.ea == blk or a + 4 == blk):
                preds.append((a, i, i.ea == blk, a + 4 == blk))
        if len(preds) != 1:
            return None
        a, br, taken, fall = preds[0]
        if taken and fall:
            return None
        on_true = (br.op.startswith("bt")) == taken  # the block runs when T is 1
        start = self.block_start(a)  # the T setter: last T writer before the branch in its straight-line run
        hi = a + (4 if br.op.endswith("/s") else 2)
        k = a - 2
        while k >= start and "t" not in writes(self.insns[k]):
            k -= 2
        if k >= start:
            # reg at blk in terms of the registers at the compare: what runs between them (the branch, its delay
            # slot) may copy or double the compared register into reg
            return self._bound_at(start, k, hi, on_true, reg)
        if start == self.entry or start in self.pr_targets or any(
                "t" in writes(self.img.insn(x)) for x in range(start, hi, 2)):
            return None     # (the entry and a PR return target have edges succ does not list)
        got = set()
        for p, succ in self.succ.items():
            if start not in succ:
                continue
            q = self.insns[p]
            if q.op in ("bt", "bf", "bt/s", "bf/s", "jsr", "bsr", "bsrf"):
                return None     # a conditional edge's T is the branch's; a call's return changes T
            kc = p + 2 if q.delayed else p
            got.add(self._bound_at(self.block_start(p), kc, None, on_true, reg, start, hi))
        return got.pop() if len(got) == 1 and None not in got else None

    def _bound_at(self, cstart, k, hi, on_true, reg, start=None, bhi=None):
        """bound() for the compare at k (its run starts at cstart); reg's value at the block from what runs after
        the compare up to hi, or (start, bhi): the branch's own run, entered right after the compare."""
        c = self.img.insn(k)
        if c.op not in ("cmp/hs", "cmp/hi"):
            return None
        lo, hi = (k + 2, hi) if start is None else (start, bhi)
        if any(self.img.insn(x).op in ("extu.b", "extu.w") for x in range(lo, hi, 2)):
            return None     # symexec keeps an extu's operand unmasked: not a value to follow past the check
        st = self.symexec(cstart, k, True)
        rv = self.symexec(lo, hi)[reg]
        if rv[0] != "x":
            return None
        name, mul, off = rv[1], rv[2], rv[3]

        def holds(r):   # register r holds name's value at the compare (r15 there as at lo: the compare keeps it)
            if R(r) == name:
                return True
            s15 = st["r15"]
            return name.startswith("@") and s15[:3] == ("x", "r15", 1) and \
                st[R(r)] == ("x", f"@{int(name[1:]) + s15[3]}", 1, 0)
        rn, rm = in_const(self, cstart, st[R(c.n)]), in_const(self, cstart, st[R(c.m)])
        if holds(c.n) and rm[0] == "c":
            N = rm[1]
            if c.op == "cmp/hs" and not on_true:
                return N, mul, off          # v < N
            if c.op == "cmp/hi" and not on_true:
                return N + 1, mul, off      # v <= N
        if holds(c.m) and rn[0] == "c":
            N = rn[1]
            if c.op == "cmp/hs" and on_true:
                return N + 1, mul, off      # N >= v
            if c.op == "cmp/hi" and on_true:
                return N, mul, off          # N > v
        return None

    def const_in(self, start, v):
        """v, or the constant every edge into the block at start leaves in the register v still holds unchanged
        (a range check's limit is often loaded before a loop head or in a delay slot of the block before)."""
        if v[0] != "x" or v[2] != 1 or v[3] != 0 or start == self.entry or start in self.pr_targets:
            return v    # (the entry and a PR return target have edges succ does not list)
        got = set()
        for p, succ in self.succ.items():
            if start not in succ:
                continue
            if self.insns[p].op in ("jsr", "bsr", "bsrf"):
                return v    # the edge returns from a call, which may change any register
            q = self.symexec(self.block_start(p), p + (4 if self.insns[p].delayed else 2))[v[1]]
            got.add(q if q[0] == "c" else None)
        return got.pop() if len(got) == 1 and None not in got else v

    def resolve_table(self, a):
        """Targets of the computed jump at a (braf/jmp through a bounded table), or None."""
        from .jumptab import table_word
        i = self.insns[a]
        blk = self.block_start(a)
        st = self.symexec(blk, a, True)
        v = st[R(i.m)]
        if v[0] == "x" and blk - 2 in self.primary and [p for p, q in self.succ.items() if blk in q] == [blk - 2] \
                and not self.insns[blk - 2].delayed and self.insns[blk - 2].op not in ("bt", "bf"):
            # a label on the jump itself, reached only by falling in (V8 8c0b8426): the run before it loads the table
            blk = self.block_start(blk - 2)
            st = self.symexec(blk, a, True)
            v = st[R(i.m)]
        if v[0] != "ld":
            return None
        size, base, reg, scale, add = v[1], v[2], v[3], v[4], v[5]
        extra = v[6] if len(v) > 6 else 0
        emul = v[7] if len(v) > 7 else 1
        b = self.bound(blk, reg)
        if b is None:
            return None
        n, mul, off = b
        if n <= 0 or n > 4096 or scale * mul != size:
            return None
        out, uns = [], table_unsigned(self, blk, a, R(i.m))
        for k in range(n):
            ea = fold_p0((base + size * k + scale * off + add) & U32)
            if any(ea + j in self.written for j in range(size)):
                return None     # a table the program writes at run time has no targets to read here
            if size == 2:
                e = self.img.u16(ea)
                e = e - 0x10000 if e & 0x8000 and not uns else e
            elif size == 4:
                e = self.img.u32(ea)
            else:
                e = self.img.data[ea - self.img.base]
                e = e - 0x100 if e & 0x80 and not uns else e
            t = (e * emul + extra + (a + 4 if i.op == "braf" else 0)) & U32
            if size == 4 and i.op == "jmp":
                t = table_word(self, a, t)
            if t & 1 or not self.img.has(t, 2):
                return None
            out.append(t)
        return out
