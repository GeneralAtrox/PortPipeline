"""ExploreFlow methods for FunctionTranslator."""
from __future__ import annotations

from .lift_model import (
    Insn, M64, TranslateError, gpr_writes, jtab, mask32,
)


class ExploreFlow:
    # ------------------------------------------------------------------------------------------------- body
    def in_body(self, a):
        return any(lo <= a < hi for lo, hi in self.body)

    def insn(self, a):
        if not self.dol.has(a, 4):
            raise TranslateError(f"code outside the image at {a:08x}")
        return self.dol.insn(a)

    def helper_family(self, t):
        for name, lo, hi in self.facts.helpers:
            if lo <= t < hi:
                return name
        return None

    def is_helper(self, t):
        """A frame helper's instructions from t to its blr (the catalog's helper_ranges), or None."""
        if self.in_body(t) or self.helper_family(t) is None:
            return None
        out = []
        a = t
        for _ in range(300):
            if not self.dol.has(a, 4):
                return None
            i = self.dol.insn(a)
            if i.op == "bclr" and (i.bo & 0x14) == 0x14 and not i.lk:
                return out
            if i.op in ("b", "bc", "bcctr", "bclr", "illegal"):
                return None
            out.append(i)
            a += 4
        return None

    def explore(self, roots=()):
        seen, leaders, work = set(), {self.entry, *roots}, [self.entry, *roots]   # roots: catch continuations (eh.py), reached only by a landing
        self.tables, self.jt_plans, self.jt_loads = {}, {}, set()   # jump tables; those switched on the index (jtab.py)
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
        if o in ("rfid", "hrfid") or (o in ("tw", "twi", "td", "tdi") and i.to == 31):
            return [], True
        return [a + 4], False

    # ------------------------------------------------------------------------------------------- jump tables
    def trace_back(self, a, n=128):
        """The instructions before a (newest first), back to a call or a branch other than a conditional one."""
        out = []
        p = a - 4
        while len(out) < n and self.in_body(p) and self.dol.has(p, 4):
            i = self.dol.insn(p)
            if i.op == "b" and not i.lk and self.dol.has(p - 4, 4):   # "ble +8; b default" before the table: the compare is further back
                prev = self.dol.insn(p - 4)
                if prev.op == "bc" and not prev.lk and prev.target == p + 4:
                    p -= 4
                    continue
            if i.op in ("b", "bcctr") or (i.op in ("bc", "bclr") and i.lk) or (i.op == "bclr" and i.bo & 0x14 == 0x14):
                break
            out.append(i)
            p -= 4
        return out

    def jump_table(self, i):
        """The targets of a bctr through a table, by running the straight-line code before it for every index the
        bounding compare allows (cmplwi rI,N then a branch or a return away when above): each index's CTR, all in the body."""
        tr = self.trace_back(i.addr)
        k = next((j for j, x in enumerate(tr) if x.op == "cmpli" and x.l == 0), None)
        if k is None:
            return self.joined_table(i)
        cmpi = tr[k]
        n = cmpi.uimm + 1
        if n > 4096:
            return None
        code = list(reversed(tr))            # oldest first
        at = len(tr) - 1 - k                 # the compare's index in code
        out = []
        for idx in range(n):
            ctr = self.mini_eval(code, at, cmpi.ra, idx)
            if ctr is None or ctr & 3 or not self.in_body(ctr):
                return self.joined_table(i)
            out.append(ctr)
        return jtab.keep(self, i, code, at, cmpi.ra, out)

    def joined_table(self, i):
        """A table whose bounding compare is behind a join: the straight-line code before the bctr starts at a block other
        branches reach, and every way into it passes the same cmplwi rI,N with rI unchanged since (first: Too Human's
        82aa9b54 under 82aa9648, a halfword table bounded by `cmplwi r9,14` at 82aa9ac8, before a byte table at 82aa9af8
        whose cases come back to it). The first compare in the straight-line code was on another register."""
        preds = self.preds_in_body()
        code, q = [], i.addr - 4
        while self.in_body(q) and self.dol.has(q, 4):
            x = self.dol.insn(q)
            if x.op in ("b", "bc", "bcctr", "bclr"):
                break
            code.append(x)
            if preds.get(q, set()) - {q - 4}:
                break
            q -= 4
        if not code:
            return jtab.inline_table(self, i)
        code.reverse()                       # oldest first
        start = code[0].addr
        for r in range(3, 32):
            if r in (12, 13):
                continue
            first = self.mini_eval(code, 0, r, 0)
            if first is None or first == self.mini_eval(code, 0, r, 1):
                continue
            n = jtab.bound_on_paths(self, start, r, preds) or jtab.inline_count(self, i, code, r) or jtab.outline_count(self, i, code, r)
            if n is None or n > 4096:
                continue
            out = []
            for idx in range(n):
                ctr = self.mini_eval(code, 0, r, idx)
                if ctr is None or ctr & 3 or not self.in_body(ctr):
                    break
                out.append(ctr)
            else:
                return jtab.keep(self, i, code, 0, r, out)
        return jtab.inline_table(self, i)

    def preds_in_body(self):
        """Address -> the addresses control comes to it from: the one before when that falls through, every branch in the
        body to it and every table already found holding it."""
        preds = {}
        for lo, hi in self.body:
            for a in range(lo, hi, 4):
                if not self.dol.has(a, 4):
                    continue
                try:
                    x = self.dol.insn(a)
                except Exception:  # noqa: BLE001  (data in the body: no edge)
                    continue
                if x.op in ("b", "bc") and not x.lk:
                    preds.setdefault(x.target, set()).add(a)
                ends = (x.op == "b" and not x.lk) or (x.op == "bcctr" and not x.lk) or (x.op == "bclr" and x.bo & 0x14 == 0x14 and not x.lk) \
                    or (x.op == "bc" and not x.lk and x.bo & 0x14 == 0x14)
                if not ends:
                    preds.setdefault(a + 4, set()).add(a)
        for site, targets in self.tables.items():
            for t in targets:
                preds.setdefault(t, set()).add(site)
        return preds

    def mini_eval(self, code, at, reg, idx, trace=None):
        """CTR after code (straight-line, oldest first) with GPR reg = idx from code[at] on; None when it does not
        come out a constant. Loads read the image. trace: gets "loads" [(pc, address)] and "rv" (jtab.py)."""
        rv = {}
        ctr = None
        img = self.dol

        def g(r):
            return rv.get(r)

        def ea(ra, off):
            b = 0 if ra == 0 else g(ra)
            return None if b is None or off is None else (b + off) & 0xFFFFFFFF

        # A copy made before the compare holds the index too (mr r10,r11; cmplwi r11,N; slwi r0,r10,2)
        same, written = {reg}, set()
        for x in reversed(code[:at]):
            if x.op == "or" and x.rs == x.rb and x.ra not in written and x.rs not in written:
                if x.rs in same:
                    same.add(x.ra)
                elif x.ra in same:
                    same.add(x.rs)
            written.update(gpr_writes(x))
        for j, x in enumerate(code):
            if j == at:
                rv.update((r, idx) for r in same)
            o = x.op
            if x.op in ("bc", "bclr", "cmpi", "cmpli", "cmp", "cmpl") or o.startswith(("st", "dcb")):
                continue
            w = gpr_writes(x)
            val = None
            try:
                if o == "addi":
                    val = ea(x.ra, x.simm)
                elif o == "addis":
                    val = ea(x.ra, x.simm << 16)
                elif o in ("ori", "oris", "xori"):
                    b = g(x.rs)
                    imm = x.uimm << 16 if o == "oris" else x.uimm
                    val = None if b is None else (b ^ imm if o == "xori" else b | imm)
                elif o == "or" and x.rs == x.rb:
                    val = g(x.rs)
                elif o == "add":
                    a_, b_ = g(x.ra), g(x.rb)
                    val = None if a_ is None or b_ is None else (a_ + b_) & M64
                elif o == "rlwinm":
                    b = g(x.rs)
                    if b is not None:
                        v = b & 0xFFFFFFFF
                        sh = x.sh
                        r = ((v << sh) | (v >> (32 - sh))) & 0xFFFFFFFF if sh else v
                        val = r & mask32(x.mb, x.me) if x.mb <= x.me else None
                elif o == "rldicl":
                    b = g(x.rs)
                    if b is not None:
                        sh = x.sh
                        r = ((b << sh) | (b >> (64 - sh))) & M64 if sh else b
                        val = r & (M64 >> x.mb)
                elif o == "extsw":
                    b = g(x.rs)
                    val = None if b is None else (b & 0xFFFFFFFF) - ((b & 0x80000000) << 1) & M64
                elif o in ("lwzx", "lbzx", "lhzx", "lhax", "lwz", "lbz", "lhz", "lha"):
                    addr = ea(x.ra, g(x.rb)) if o.endswith("x") else ea(x.ra, x.d)
                    if addr is not None and trace is not None:
                        trace["loads"].append((x.addr, addr))
                    if addr is not None:
                        if o.startswith("lw"):
                            val = img.u32(addr)
                        elif o.startswith("lb"):
                            val = img.u8(addr)
                        else:
                            val = img.u16(addr)
                            if o.startswith("lha") and val & 0x8000:
                                val = (val - 0x10000) & M64
                elif o == "mtspr" and x.spr == 9:
                    ctr = g(x.rd)
                    continue
            except Exception:  # noqa: BLE001  (a read outside the image, like a pointer in bss seen as 0: that value is unknown)
                val = None
            for r in w:
                if val is None:
                    rv.pop(r, None)
                else:
                    rv[r] = val & M64
        if trace is not None:
            trace["rv"] = rv
        return ctr
