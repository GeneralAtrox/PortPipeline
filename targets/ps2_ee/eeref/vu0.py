"""VU0 in macro mode (COP2), from instruction words."""
from . import fp
from .memory import Fault

M128 = (1 << 128) - 1


def lanes(v):
    return [v >> i & 0xffffffff for i in (0, 32, 64, 96)]


def signed16(v):
    return (v & 0x7fff) - (v & 0x8000)


class VU0:
    """vf registers are 128-bit integers with x lowest. acc likewise. Division results wait for vwaitq."""

    def reset_vu(self):
        self.vf = [0]*32
        self.vf[0] = 0x3f800000 << 96
        self.vi = [0]*16
        self.vacc = self.mac = self.vstatus = self.clip = 0
        self.q, self.i, self.rnd = 0, 0, 0x3f800000
        self.q_late = False

    def put(self, target, mask, new):
        """mask bit 3 is x. target: a register number, or None for the accumulator."""
        if target == 0:
            return
        old = lanes(self.vacc if target is None else self.vf[target])
        word = sum((new[k] if mask >> 3-k & 1 else old[k]) << 32*k for k in range(4))
        if target is None:
            self.vacc = word
        else:
            self.vf[target] = word

    def arith(self, target, mask, results):
        mac = 0
        out = [0]*4
        for k in range(4):
            if mask >> 3-k & 1:
                bits, flags = results[k]
                out[k] = bits
                bit = 3 - k
                mac |= (int(not bits & 0x7fffffff) | (bits >> 31) << 4 | int(flags == fp.UNDER) << 8
                        | int(flags == fp.OVER) << 12) << bit
        self.mac = mac
        now = sum(int(bool(mac >> 4*n & 15)) << n for n in range(4))
        self.vstatus = self.vstatus & 0xff0 | now | now << 6
        self.put(target, mask, out)

    def quotient(self):
        if self.q_late:
            raise Fault("reads Q before vwaitq")
        return self.q

    def read_control(self, n):
        if n < 16:
            return self.vi[n]
        if n == 22:
            return self.quotient()
        if n == 20:
            return self.rnd & 0x7fffff
        return {16: self.vstatus, 17: self.mac, 18: self.clip, 21: self.i}[n]

    def write_control(self, n, value):
        value &= 0xffffffff
        if n < 16:
            if n:
                self.vi[n] = value & 0xffff
        elif n == 16:
            self.vstatus = self.vstatus & 0x3f | value & 0xfc0
        elif n == 18:
            self.clip = value & 0xffffff
        elif n == 20:
            self.rnd = value & 0x7fffff | 0x3f800000
        elif n == 21:
            self.i = value
        elif n == 22:
            self.q, self.q_late = value, False
        elif n != 17:
            raise Fault("VU0 control register")

    def macro(self, w):
        mask, t, s, d, fn = w >> 21 & 15, w >> 16 & 31, w >> 11 & 31, w >> 6 & 31, w & 63
        if fn >= 60:
            return self.macro2(w, fn & 3 | d << 2, mask, t, s)
        a, b = lanes(self.vf[s]), lanes(self.vf[t])
        if fn < 28:
            kind, second = fn >> 2, [b[fn & 3]]*4
            kind = ("add", "sub", "madd", "msub", "max", "min", "mul")[kind]
        elif fn < 48 and fn != 46:
            kind = {28: "mul", 29: "max", 30: "mul", 31: "min", 32: "add", 33: "madd", 34: "add", 35: "madd", 36: "sub",
                    37: "msub", 38: "sub", 39: "msub", 40: "add", 41: "madd", 42: "mul", 43: "max", 44: "sub",
                    45: "msub", 47: "min"}[fn]
            second = b
            if fn < 40:
                second = [self.quotient() if fn in (28, 32, 33, 36, 37) else self.i]*4
        elif fn == 46:
            return self.outer(d, a, b, True)
        else:
            return self.integer(fn, t, s, d)
        if kind in ("max", "min"):
            pick = max if kind == "max" else min
            return self.put(d, mask, [pick(x, y, key=fp.raw_order) for x, y in zip(a, second)])
        self.arith(d, mask, self.combine(kind, a, second))

    def combine(self, kind, a, b):
        if kind in ("add", "sub", "mul"):
            return [getattr(fp, kind)(x, y) for x, y in zip(a, b)]
        flip = 0x80000000 if kind == "msub" else 0
        return [fp.add(c, fp.mul(x, y)[0] ^ flip) for x, y, c in zip(a, b, lanes(self.vacc))]

    def outer(self, target, a, b, subtract):
        products = [fp.mul(a[(k+1) % 3], b[(k+2) % 3]) for k in range(3)]
        if subtract:
            products = [fp.add(c, p ^ 0x80000000) for c, (p, _) in zip(lanes(self.vacc), products)]
        self.arith(target, 14, [*products, (0, 0)])

    def integer(self, fn, t, s, d):
        a, b = self.vi[s & 15], self.vi[t & 15]
        if fn == 50:
            d, value = t, a + (d & 15) - (d & 16)
        elif fn in (48, 49, 52, 53):
            value = {48: a + b, 49: a - b, 52: a & b, 53: a | b}[fn]
        else:
            raise Fault("VU0 microprogram call")
        if d & 15:
            self.vi[d & 15] = value & 0xffff

    def macro2(self, w, code, mask, t, s):
        a, b = lanes(self.vf[s]), lanes(self.vf[t])
        if code < 16 or 24 <= code < 28:
            kind = ("add", "sub", "madd", "msub", "", "", "mul")[code >> 2]
            return self.arith(None, mask, self.combine(kind, a, [b[code & 3]]*4))
        if code < 24:
            bits = (0, 4, 12, 15)[code & 3]
            convert = fp.from_int if code < 20 else fp.to_int
            return self.put(t, mask, [convert(x, bits) for x in a])
        if code == 29:
            return self.put(t, mask, [x & 0x7fffffff for x in a])
        if code == 31:
            return self.clipping(a, b[3])
        if code == 46:
            return self.outer(None, a, b, False)
        if code == 47:
            return None
        if code < 46:
            kind = {28: "mul", 30: "mul", 32: "add", 33: "madd", 34: "add", 35: "madd", 36: "sub", 37: "msub", 38: "sub",
                    39: "msub", 40: "add", 41: "madd", 42: "mul", 44: "sub", 45: "msub"}[code]
            second = b if code >= 40 else [self.quotient() if code in (28, 32, 33, 36, 37) else self.i]*4
            return self.arith(None, mask, self.combine(kind, a, second))
        if code == 48:
            return self.put(t, mask, a)
        if code == 49:
            return self.put(t, mask, a[1:] + a[:1])
        if 56 <= code <= 58:
            return self.divide(code, a[w >> 21 & 3], b[w >> 23 & 3])
        if code == 59:
            self.q_late = False
            return None
        if code == 60:
            if t & 15:
                self.vi[t & 15] = a[w >> 21 & 3] & 0xffff
            return None
        if code == 61:
            return self.put(t, mask, [signed16(self.vi[s & 15]) & 0xffffffff]*4)
        return self.memory_or_random(w, code, mask, t, s, a, b)

    def memory_or_random(self, w, code, mask, t, s, a, b):
        if 52 <= code <= 55:
            base = (t if code & 1 else s) & 15
            if code >= 54 and base:
                self.vi[base] = self.vi[base] - 1 & 0xffff
            where = 0x11004000 + (self.vi[base] << 4 & 0xfff)
            if code & 1:
                for k in range(4):
                    if mask >> 3-k & 1:
                        self.memory.store(where + 4*k, 4, a[k])
            else:
                self.put(t, mask, [self.memory.load(where + 4*k, 4) if mask >> 3-k & 1 else 0 for k in range(4)])
            if code < 54 and base:
                self.vi[base] = self.vi[base] + 1 & 0xffff
            return
        if code == 64:
            r = self.rnd
            self.rnd = (r << 1 ^ (r >> 4 ^ r >> 22) & 1) & 0x7fffff | 0x3f800000
        if code in (64, 65):
            self.put(t, mask, [self.rnd]*4)
        elif code in (66, 67):
            value = a[w >> 21 & 3]
            self.rnd = (value ^ (self.rnd if code == 67 else 0)) & 0x7fffff | 0x3f800000
        else:
            raise Fault("VU0 instruction")

    def clipping(self, a, w):
        limit = fp.order(w & 0x7fffffff)
        now = 0
        for k in range(3):
            v = fp.order(a[k])
            now |= int(v > limit) << 2*k | int(v < -limit) << 2*k+1
        self.clip = (self.clip << 6 | now) & 0xffffff

    def divide(self, code, a, b):
        """vdiv a/b, vsqrt of b, vrsqrt a/root(b). Invalid and divide-by-zero are status bits 4 and 5, then sticky."""
        flags = 0
        zero = not b & 0x7f800000
        sign = (a ^ b) & 0x80000000
        if code == 57:
            flags = 0x10 if b >> 31 and not zero else 0
            self.q = fp.sqrt(b)
        elif zero:
            flags = 0x20 if a & 0x7f800000 else 0x10
            self.q = sign | fp.BIG
        else:
            if code == 58:
                flags = 0x10 if b >> 31 else 0
                b = fp.sqrt(b)
            self.q = fp.div(a, b)[0]
        self.vstatus = self.vstatus & 0xfcf | flags | flags << 6
        self.q_late = True
