"""Direct R5900 execution from guest words, for expected answers. Shares nothing with the translator."""
from . import fp
from .memory import Fault, M64
from .mmi import MMI, M32, M128, divide, sg
from .vu0 import VU0, signed16
from .watch import Watch

FLAG_O, FLAG_U, FLAG_I, FLAG_D = 0x8000, 0x4000, 0x20000, 0x10000


class CPU(MMI, VU0, Watch):
    def __init__(self, memory, pc):
        self.memory, self.pc = memory, pc
        self.r = [0]*32                 # 128-bit
        self.f = [0]*32
        self.hi = self.lo = 0           # 128-bit: HI1 and LO1 are the upper halves
        self.sa = self.acc = 0
        self.fcr31 = 0x01000001
        self.status = 0x70030c11
        self.pending = None             # (target, is a call) while the delay slot runs
        self.watch()
        self.reset_vu()

    def set(self, d, value):
        """A 64-bit result: the upper half of the register stays."""
        if d:
            self.r[d] = self.r[d] >> 64 << 64 | value & M64
            self.source[d] = (None, None)
            self.scale[d] = 0

    def set128(self, d, value):
        if d:
            self.r[d] = value & M128
            self.source[d] = (None, None)

    def step(self):
        w = self.memory.image.word(self.pc)
        pending, self.pending = self.pending, None
        self.following = self.pc + 4
        self.execute(w)
        self.pc = self.following & M32
        if pending:
            if self.pending:
                raise Fault("branch in a delay slot")
            self.pc = pending[0]
            return pending
        return None

    def branch(self, taken, target, likely=False, call=False):
        if taken:
            self.pending = (target & M32, call)
        elif likely:
            self.following = self.pc + 8
        else:
            self.pending = (self.pc + 8 & M32, False)

    def execute(self, w):
        op, s, t = w >> 26, w >> 21 & 31, w >> 16 & 31
        imm = signed16(w)
        x, y = self.r[s] & M64, self.r[t] & M64
        near = self.pc + 4 + imm*4
        if op == 0:
            self.special(w, w & 63, s, t, w >> 11 & 31, w >> 6 & 31, x, y)
        elif op == 1:
            self.regimm(s, t, x, imm, near)
        elif op in (2, 3):
            if op == 3:
                self.set(31, sg(self.pc + 8, 32))
            self.branch(True, self.pc + 4 & 0xf0000000 | (w & 0x3ffffff) << 2, call=op == 3)
        elif op in (4, 5, 6, 7, 20, 21, 22, 23):
            taken = (x == y, x != y, sg(x, 64) <= 0, sg(x, 64) > 0)[op & 3]
            self.compare(x, 0 if op & 2 else y, s, 0 if op & 2 else t)
            self.branch(taken, near, op >= 20)
        elif op in (8, 9, 24, 25):
            wide = op >= 24
            total = sg(x, 64 if wide else 32) + imm
            if not op & 1 and total != sg(total, 64 if wide else 32):
                raise Fault("integer overflow trap")
            source = self.source[s]
            self.set(t, sg(total, 64 if wide else 32))
            if t:
                self.source[t] = source
        elif op in (10, 11):
            self.compare(x, imm & M64, s, 0, op == 11, imm if op == 11 else 0)
            self.set(t, int(sg(x, 64) < imm if op == 10 else x < imm & M64))
        elif op in (12, 13, 14):
            u = w & 0xffff
            source, scale = self.source[s], self.scale[s]
            self.set(t, (x & u, x | u, x ^ u)[op-12])
            self.scale[t] = scale
            if t and op == 13:
                self.source[t] = source
            elif t:
                self.source[t] = (None, source[1] or source[0])
        elif op == 15:
            self.set(t, sg(w << 16, 32))
        elif op == 16:
            self.system(w, s, t, w >> 11 & 31, w & 63, y)
        elif op == 17:
            self.cop1(w, s, t, w >> 11 & 31, w >> 6 & 31, w & 63, near)
        elif op == 18:
            self.cop2(w, s, t, w >> 11 & 31, near)
        elif op == 28:
            self.mmi(w)
        else:
            self.base = s
            self.access(op, t, x + imm & M32)

    def special(self, w, fn, s, t, d, h, x, y):
        if fn in (0, 2, 3, 4, 6, 7):
            n = h if fn < 4 else x & 31
            v = (sg(y, 32) if fn & 3 == 3 else y & M32)
            self.shifted(d, t, sg(v >> n if fn & 2 else v << n, 32), n if fn & 2 else -n)
        elif fn in (20, 22, 23, 56, 58, 59, 60, 62, 63):
            n = x & 63 if fn < 24 else h + (32 if fn >= 60 else 0)
            v = sg(y, 64) if fn & 3 == 3 else y
            self.shifted(d, t, v >> n if fn & 2 else v << n, n if fn & 2 else -n)
        elif fn in (8, 9):
            if fn == 9:
                self.set(d, sg(self.pc + 8, 32))
            self.branch(True, x & M32, call=fn == 9)
        elif fn in (10, 11):
            self.compare(y, 0, t, 0)
            if (y == 0) == (fn == 10):
                source = self.source[s]
                self.set(d, x)
                if d:
                    self.source[d] = source
        elif fn == 15:
            pass
        elif fn in (16, 18):
            self.set(d, self.hi if fn == 16 else self.lo)
        elif fn == 17:
            self.hi = self.hi >> 64 << 64 | x
        elif fn == 19:
            self.lo = self.lo >> 64 << 64 | x
        elif 24 <= fn <= 27:
            self.multiply_divide(fn, 0, x, y, d)
        elif 32 <= fn <= 35 or 44 <= fn <= 47:
            n = 32 if fn < 40 else 64
            total = sg(x, n) - sg(y, n) if fn & 2 else sg(x, n) + sg(y, n)
            if not fn & 1 and total != sg(total, n):
                raise Fault("integer overflow trap")
            self.combined(d, s, t, sg(total, n))
        elif 36 <= fn <= 39:
            self.combined(d, s, t, (x & y, x | y, x ^ y, ~(x | y))[fn-36])
        elif fn == 40:
            self.set(d, self.sa)
        elif fn == 41:
            self.sa = x & 15
        elif fn in (42, 43):
            self.compare(x, y, s, t, fn == 43)
            self.set(d, int(sg(x, 64) < sg(y, 64) if fn == 42 else x < y))
        elif fn in (48, 49, 50, 51, 52, 54):
            self.trap(fn - 48, x, y)
        else:
            raise Fault("system call, break or reserved instruction")

    def shifted(self, d, t, value, right):
        (p, i), scale = self.source[t], self.scale[t] + right
        whole = value & M64 == self.r[t] & M64
        self.set(d, value)
        if d:
            self.source[d], self.scale[d] = (p, i) if whole else (None, i or p), scale

    def combined(self, d, s, t, value):
        self.follow(32, s, t)
        source, scale = self.source[32], self.scale[s] or self.scale[t]
        self.set(d, value)
        if d:
            self.source[d], self.scale[d] = source, scale

    def trap(self, kind, x, y):
        a, b = sg(x, 64), sg(y, 64)
        if {0: a >= b, 1: x >= y, 2: a < b, 3: x < y, 4: x == y, 6: x != y}[kind]:
            raise Fault("trap instruction")

    def regimm(self, s, t, x, imm, near):
        if t in (0, 1, 2, 3, 16, 17, 18, 19):
            taken = (sg(x, 64) >= 0) == bool(t & 1)
            self.compare(x, 0, s, 0)
            if t & 16:
                self.set(31, sg(self.pc + 8, 32))
            self.branch(taken, near, bool(t & 2), bool(t & 16) and taken)
        elif t in (8, 9, 10, 11, 12, 14):
            self.trap(t - 8, x, imm & M64)
        elif t == 24:
            self.sa = (x ^ imm) & 15
        elif t == 25:
            self.sa = (x ^ imm) << 1 & 14
        else:
            raise Fault("reserved instruction")

    def pair(self, pipe, lo, hi):
        """Write one pipeline's LO and HI: each a sign-extended word."""
        keep = M64 << 64*(1 - pipe)
        self.lo = self.lo & keep | (sg(lo, 32) & M64) << 64*pipe
        self.hi = self.hi & keep | (sg(hi, 32) & M64) << 64*pipe

    def multiply_divide(self, fn, pipe, a, b, d):
        unsigned = fn & 1
        x, y = (a & M32, b & M32) if unsigned else (sg(a, 32), sg(b, 32))
        if fn & 2:
            self.pair(pipe, *divide(x, y, unsigned))
        else:
            self.pair(pipe, x*y, x*y >> 32)
            self.set(d, sg(x*y, 32))

    def accumulate(self, pipe, unsigned, a, b, d):
        x, y = (a & M32, b & M32) if unsigned else (sg(a, 32), sg(b, 32))
        old = (self.hi >> 64*pipe & M32) << 32 | self.lo >> 64*pipe & M32
        total = old + x*y
        self.pair(pipe, total, total >> 32)
        self.set(d, sg(total, 32))

    def access(self, op, t, a):
        m = self.memory
        if op in (47, 51):              # cache, pref: memory is coherent
            return
        if op == 30:
            self.set128(t, m.load(a & ~15, 16))
            self.load_source(t, a & ~15, 16)
        elif op == 31:
            self.save_source(t, a & ~15, 16)
            m.store(a & ~15, 16, self.r[t])
        elif op == 54:
            value = m.load(a & ~15, 16)
            if t:
                self.vf[t] = value
        elif op == 62:
            m.store(a & ~15, 16, self.vf[t])
        elif op == 49:
            self.f[t] = m.load(a, 4)
            self.fsource[t] = self.stored.get(a, (("memory", a, 4), None))[0]
        elif op == 57:
            self.stored[a] = (self.fsource[t], None)
            m.store(a, 4, self.f[t])
        elif op in (26, 27, 34, 38, 42, 44, 45, 46):
            self.unaligned(op, t, a)
        elif op in (32, 33, 35, 36, 37, 39, 55):
            size = {32: 1, 33: 2, 35: 4, 36: 1, 37: 2, 39: 4, 55: 8}[op]
            value = m.load(a, size)
            self.set(t, sg(value, 8*size) if op < 36 else value)
            self.load_source(t, a, size)
        elif op in (40, 41, 43, 63):
            size = {40: 1, 41: 2, 43: 4, 63: 8}[op]
            self.save_source(t, a, size)
            m.store(a, size, self.r[t] & M64)
        else:
            raise Fault("reserved instruction")

    def unaligned(self, op, t, a):
        """Byte by byte: "left" moves the register's top bytes to the addresses from a down, "right" its bottom up."""
        n = 8 if op in (26, 27, 44, 45) else 4
        left = op in (26, 34, 42, 44)
        k = a % n
        reg = list((self.r[t] & (1 << 8*n) - 1).to_bytes(n, "little"))
        if 0x10000000 <= self.memory.locate(a) < 0x70000000:
            raise Fault("unaligned access to a device")
        places = [(n-1-j, a-j) for j in range(k+1)] if left else [(j, a+j) for j in range(n-k)]
        if op >= 40:
            for i, at in places:
                self.memory.store(at, 1, reg[i])
            return
        source = ("memory", a - k, 4)
        for i, at in places:
            reg[i] = self.memory.load(at, 1)
        value = int.from_bytes(bytes(reg), "little")
        if n == 8:
            self.set(t, value)
        elif left or k == 0:
            self.set(t, sg(value, 32))
        else:
            self.set(t, self.r[t] & M64 ^ self.r[t] & M32 | value)
        if t:
            self.source[t] = (source, None)

    def system(self, w, s, t, d, fn, y):
        if s == 0 and d == 12 and not w & 0x7ff:
            self.set(t, sg(self.status, 32))
        elif s == 16 and fn in (56, 57):
            self.status = self.status | 0x10000 if fn == 56 else self.status & ~0x10000
            self.memory.trace += [3, fn]
        else:
            raise Fault("system control instruction")

    def cop2(self, w, s, t, d, near):
        if s == 1:
            self.set128(t, self.vf[d])
        elif s == 2:
            self.set(t, sg(self.read_control(d), 32))
        elif s == 5:
            if d:
                self.vf[d] = self.r[t]
        elif s == 6:
            self.write_control(d, self.r[t])
        elif s >= 16:
            self.macro(w)
        else:
            raise Fault("VU0 branch")

    def flags(self, cause):
        self.fcr31 = self.fcr31 & ~(FLAG_O | FLAG_U)
        if cause == fp.OVER:
            self.fcr31 |= FLAG_O | 0x10
        elif cause == fp.UNDER:
            self.fcr31 |= FLAG_U | 0x08

    def cop1(self, w, s, t, d, h, fn, near):
        f = self.f
        if s == 0:
            self.set(t, sg(f[d], 32))
        elif s == 4:
            f[d] = self.r[t] & M32
            self.fsource[d] = self.source[t][0]
        elif s == 2 and d == 31:
            self.set(t, sg(self.fcr31, 32))
        elif s == 6 and d == 31:
            self.fcr31 = self.r[t] & 0x83c078 | 0x01000001
        elif s == 8:
            self.branch(bool(self.fcr31 & 0x800000) == bool(t & 1), near, bool(t & 2))
        elif s == 20 and fn == 32:
            f[h] = fp.from_int(f[d])
            self.fsource[h] = None
        elif s == 16:
            if fn in (50, 52, 54):
                self.compare_floats(fp.order, f[d], f[t], d, t)
            elif fn not in (24, 25, 26, 30, 31, 48):
                self.fsource[h] = self.fsource[d] if fn == 6 else None
            self.single(f[d], f[t], h, fn)
        else:
            raise Fault("reserved instruction")

    def single(self, a, b, h, fn):
        f = self.f
        if fn < 3 or 24 <= fn <= 26:
            bits, cause = (fp.add, fp.sub, fp.mul)[fn & 3](a, b)
        elif 28 <= fn <= 31:
            product, first = fp.mul(a, b)
            bits, cause = fp.add(self.acc, product ^ (0x80000000 if fn & 1 else 0))
            if first == fp.OVER:
                cause = first
        elif fn in (5, 6, 7):
            f[h] = (a & 0x7fffffff, a, a ^ 0x80000000)[fn-5]
            if fn != 6:
                self.flags(0)
            return
        elif fn in (3, 4, 22):
            f[h] = self.root_divide(a, b, fn)
            return
        elif fn == 36:
            f[h] = fp.to_int(a)
            return
        elif fn in (40, 41):
            f[h] = (max if fn == 40 else min)(a, b, key=fp.raw_order)
            self.flags(0)
            return
        elif fn in (48, 50, 52, 54):
            x, y = fp.order(a), fp.order(b)
            truth = {48: False, 50: x == y, 52: x < y, 54: x <= y}[fn]
            self.fcr31 = self.fcr31 & ~0x800000 | int(truth) << 23
            return
        else:
            raise Fault("reserved instruction")
        self.flags(cause)
        if fn in (24, 25, 26, 30, 31):
            self.acc = bits
        else:
            f[h] = bits

    def root_divide(self, a, b, fn):
        self.fcr31 &= ~(FLAG_I | FLAG_D)
        zero = not b & 0x7f800000
        if fn == 4:
            if zero:
                return b & 0x80000000
            if b >> 31:
                self.fcr31 |= FLAG_I | 0x40
            return fp.sqrt(b)
        if zero:
            invalid = fn == 3 and not a & 0x7f800000
            self.fcr31 |= FLAG_I | 0x40 if invalid else FLAG_D | 0x20
            return (a ^ b) & 0x80000000 | fp.BIG
        if fn == 22:
            if b >> 31:
                self.fcr31 |= FLAG_I | 0x40
            b = fp.sqrt(b)
        return fp.div(a, b)[0]
