"""COP1. Physical storage stays fixed across Status.FR transitions."""
import math
import struct
from fractions import Fraction
from .tlb import Fault

MASK = (1 << 64) - 1


def signed(value, bits=64):
    top = 1 << (bits - 1)
    return (value & (top - 1)) - (value & top)


def real(bits, n):
    return struct.unpack(">f" if n == 32 else ">d", bits.to_bytes(n // 8, "big"))[0]


def encode(x, n):
    try:
        return int.from_bytes(struct.pack(">f" if n == 32 else ">d", x), "big")
    except OverflowError:
        return encode(math.copysign(math.inf, x), n)


class FPU:
    def __init__(self):
        self.f = [0] * 32
        self.fcsr = 0

    def lane(self, reg, n):
        if self.cp[12] & 0x4000000:
            return reg, 0
        return reg & ~1, 32 if n == 32 and reg & 1 else 0

    def get(self, reg, n):
        slot, shift = self.lane(reg, n)
        return self.f[slot] >> shift & ((1 << n) - 1)

    def put(self, reg, value, n):
        slot, shift = self.lane(reg, n)
        mask = ((1 << n) - 1) << shift
        self.f[slot] = self.f[slot] & ~mask | (value << shift) & mask

    def flag(self, flags):
        self.fcsr |= flags << 12
        if (self.fcsr >> 7) & flags:
            raise Fault(15)
        self.fcsr |= flags << 2

    def flush(self, value, n):
        if 0 < abs(value) < 2.0 ** (-126 if n == 32 else -1022) and self.fcsr & 0x1000000:
            return math.copysign(0.0, value)
        return value

    def rounded(self, x, exact, n):
        if math.isnan(x):
            return 0x7fbfffff if n == 32 else 0x7ff7ffffffffffff
        bits = encode(x, n)
        nearest = real(bits, n)
        if exact is not None and exact != nearest:
            mode = self.fcsr & 3
            up = mode == 2 or mode == 1 and exact < 0
            if mode and (nearest < exact if up else nearest > exact):
                bits += 1 if up == (math.copysign(1, nearest) > 0) else -1
            tiny = abs(nearest) < 2.0 ** (-126 if n == 32 else -1022)
            self.flag(5 if math.isinf(nearest) else 3 if tiny else 1)
        value = real(bits, n)
        if self.flush(value, n) != value:
            self.flag(3)
            return bits & (1 << (n - 1))
        return bits

    def cop1(self, fmt, t, s, d, op):
        if fmt in (0, 1, 2):
            if fmt == 2:
                result = self.fcsr if s == 31 else 0xa00
            else:
                result = self.get(s, 64 if fmt else 32)
            self.r[t] = result if fmt == 1 else signed(result, 32)
            return
        if fmt in (4, 5, 6):
            if fmt == 6:
                if s == 31:
                    self.fcsr = self.r[t] & 0x183ffff
            else:
                self.put(s, self.r[t], 64 if fmt == 5 else 32)
            return
        if fmt not in (16, 17, 20, 21):
            raise Fault(10)
        n = 64 if fmt & 1 else 32
        raw = self.get(s, n)
        self.fcsr &= ~0x3f000
        if op in (5, 6, 7):
            sign = 1 << (n - 1)
            self.put(d, {5: raw & ~sign, 6: raw, 7: raw ^ sign}[op], n)
            return
        x = signed(raw, n) if fmt >= 20 else self.flush(real(raw, n), n)
        y = self.flush(real(self.get(t, n), n), n)
        if op >= 48:
            unordered = math.isnan(x) or math.isnan(y)
            if unordered and op & 8:
                self.flag(16)
            cond = bool((op & 1 and unordered) or (op & 2 and x == y) or (op & 4 and x < y))
            self.fcsr = (self.fcsr & ~0x800000) | (cond << 23)
            return
        if 8 <= op <= 15 or op in (36, 37):
            mode = (self.fcsr if op >= 36 else op) & 3
            width = 64 if op < 12 or op == 37 else 32
            limit = 1 << (width - 1)
            result = (round, math.trunc, math.ceil, math.floor)[mode](x) if math.isfinite(x) else limit
            if not -limit <= result < limit:
                self.flag(16)
                result = limit - 1
            elif result != x:
                self.flag(1)
            self.put(d, result, width)
            return
        exact = None
        if op in (32, 33):
            n = 64 if op == 33 else 32
            result = float(x)
            if math.isfinite(x):
                exact = Fraction(x)
        elif op == 4:
            result = math.sqrt(x) if x >= 0 else math.nan
            if math.isfinite(result) and Fraction(result) ** 2 != Fraction(x):
                exact = Fraction(result) + (1 if Fraction(result)**2 < Fraction(x) else -1) * Fraction(1, 2**1100)
        elif op == 3 and y == 0:
            result = math.nan if x == 0 or math.isnan(x) else math.copysign(math.inf, x * math.copysign(1, y))
            if math.isfinite(x) and x:
                self.flag(8)
        elif op < 4:
            calc = (lambda a,b: a+b, lambda a,b: a-b, lambda a,b: a*b, lambda a,b: a/b)[op]
            result = calc(x, y)
            if math.isfinite(x) and math.isfinite(y):
                exact = calc(Fraction(x), Fraction(y))
        else:
            raise Fault(10)
        if math.isnan(result):
            self.flag(16)
        self.put(d, self.rounded(result, exact, n), n)
