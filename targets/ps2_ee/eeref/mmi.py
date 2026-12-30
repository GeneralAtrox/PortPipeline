"""The 128-bit integer (MMI) instructions, on lists of lanes. Lane 0 is the lowest."""
from .memory import Fault

M32, M64, M128 = (1 << 32) - 1, (1 << 64) - 1, (1 << 128) - 1


def sg(v, n):
    v &= (1 << n) - 1
    return v - (1 << n) if v >> n-1 else v


def cut(v, n):
    mask = (1 << n) - 1
    return [v >> i & mask for i in range(0, 128, n)]


def scut(v, n):
    return [sg(x, n) for x in cut(v, n)]


def glue(xs, n):
    mask, v = (1 << n) - 1, 0
    for x in reversed(xs):
        v = v << n | x & mask
    return v


def clamp(v, n, unsigned=False):
    low, high = (0, (1 << n) - 1) if unsigned else (-(1 << n-1), (1 << n-1) - 1)
    return min(max(v, low), high)


def quotient(a, b):
    q = abs(a) // abs(b)
    return -q if (a < 0) != (b < 0) else q


def divide(a, b, unsigned=False):
    """(lo, hi). A zero divisor gives what the divider leaves: all ones (or 1 for a negative dividend) and a."""
    if not b:
        return (1 if a < 0 else -1), a
    q = a // b if unsigned else quotient(a, b)
    return q, a - q*b


class MMI:
    def mmi(self, w):
        s, t, d, h, fn = w >> 21 & 31, w >> 16 & 31, w >> 11 & 31, w >> 6 & 31, w & 63
        a, b = self.r[s], self.r[t]
        if fn in (8, 9, 40, 41):
            result = {8: self.mmi0, 40: self.mmi1, 9: self.mmi2, 41: self.mmi3}[fn](h, a, b)
            if result is not None:
                self.set128(d, result)
        elif fn in (0, 1, 32, 33):
            self.accumulate(fn >> 5, fn & 1, a, b, d)
        elif fn == 4:
            low = 0
            for k in (0, 1):
                x = a >> 32*k & M32
                x ^= M32 if x >> 31 else 0
                low |= (31 - x.bit_length()) << 32*k
            self.set(d, low)
        elif 16 <= fn <= 19:
            if fn in (16, 18):
                self.set(d, (self.hi if fn == 16 else self.lo) >> 64)
            elif fn == 17:
                self.hi = self.hi & M64 | (a & M64) << 64
            else:
                self.lo = self.lo & M64 | (a & M64) << 64
        elif 24 <= fn <= 27:
            self.multiply_divide(fn, 1, a, b, d)
        elif fn == 48:
            self.set128(d, self.pmfhl(h))
        elif fn == 49 and h == 0:
            x = cut(a, 32)
            hi, lo = cut(self.hi, 32), cut(self.lo, 32)
            lo[0], hi[0], lo[2], hi[2] = x
            self.hi, self.lo = glue(hi, 32), glue(lo, 32)
        elif fn in (52, 54, 55, 60, 62, 63):
            n = 16 if fn < 56 else 32
            k = h % n
            op = fn & 3
            xs = scut(b, n) if op == 3 else cut(b, n)
            self.set128(d, glue([x << k if op == 0 else x >> k for x in xs], n))
        else:
            raise Fault("reserved instruction")

    def pmfhl(self, h):
        lo, hi = cut(self.lo, 32), cut(self.hi, 32)
        if h == 0:
            return glue([lo[0], hi[0], lo[2], hi[2]], 32)
        if h == 1:
            return glue([lo[1], hi[1], lo[3], hi[3]], 32)
        if h == 2:
            return glue([clamp(sg(hi[k] << 32 | lo[k], 64), 32) for k in (0, 2)], 64)
        if h == 3:
            x, y = cut(self.lo, 16), cut(self.hi, 16)
            return glue([x[0], x[2], y[0], y[2], x[4], x[6], y[4], y[6]], 16)
        return glue([clamp(sg(x, 32), 16) for x in lo[:2] + hi[:2] + lo[2:] + hi[2:]], 16)

    def mmi0(self, h, a, b):
        n = {0: 32, 1: 16, 2: 8}.get(h >> 2 & 3)
        kind = h & 3
        if n and h < 16:
            pairs = list(zip(scut(a, n), scut(b, n)))
            if kind == 3 and n == 8:
                raise Fault("reserved instruction")
            return glue([(x + y, x - y, -(x > y), max(x, y))[kind] for x, y in pairs], n)
        if n and kind < 2:
            return glue([clamp(x + y if kind == 0 else x - y, n) for x, y in zip(scut(a, n), scut(b, n))], n)
        if n and kind == 2:
            half = 64 // n
            return glue([v for pair in zip(cut(b, n)[:half], cut(a, n)[:half]) for v in pair], n)
        if n:
            return glue(cut(b, n)[::2] + cut(a, n)[::2], n)
        if h == 30:
            return glue([(x & 31) << 3 | (x >> 5 & 31) << 11 | (x >> 10 & 31) << 19 | (x >> 15 & 1) << 31
                         for x in cut(b, 32)], 32)
        return glue([x >> 3 & 31 | (x >> 11 & 31) << 5 | (x >> 19 & 31) << 10 | (x >> 31) << 15 for x in cut(b, 32)], 32)

    def mmi1(self, h, a, b):
        if h == 27:
            return ((a << 128 | b) >> 8*self.sa) & M128
        n = (32, 16, 8, 0)[h >> 2 & 3]
        kind = h & 3
        if h == 4:
            x, y = cut(a, 16), cut(b, 16)
            return glue([p - q if k < 4 else p + q for k, (p, q) in enumerate(zip(x, y))], 16)
        if h in (1, 5):
            return glue([clamp(abs(x), n) for x in scut(b, n)], n)
        if h < 16:
            return glue([-(x == y) if kind == 2 else min(x, y) for x, y in zip(scut(a, n), scut(b, n))], n)
        if kind < 2:
            return glue([clamp(x + y if kind == 0 else x - y, n, True) for x, y in zip(cut(a, n), cut(b, n))], n)
        half = 64 // n
        return glue([v for pair in zip(cut(b, n)[half:], cut(a, n)[half:]) for v in pair], n)

    def wide(self, a, b, unsigned, sign=0):
        """Two 32 x 32 products; sign adds them to (or takes them from) the HI:LO pairs."""
        lo, hi, out = [], [], []
        for k in (0, 2):
            x, y = cut(a, 32)[k], cut(b, 32)[k]
            p = x*y if unsigned else sg(x, 32)*sg(y, 32)
            if sign:
                p = (cut(self.hi, 32)[k] << 32 | cut(self.lo, 32)[k]) + sign*p
            out.append(p)
            lo.append(sg(p, 32))
            hi.append(sg(p >> 32, 32))
        self.lo, self.hi = glue(lo, 64), glue(hi, 64)
        return glue(out, 64)

    def halves(self, a, b, sign):
        ps = [x*y for x, y in zip(scut(a, 16), scut(b, 16))]
        if sign:
            lo, hi = cut(self.lo, 32), cut(self.hi, 32)
            old = lo[:2] + hi[:2] + lo[2:] + hi[2:]
            ps = [x + sign*p for x, p in zip(old, ps)]
        self.lo, self.hi = glue(ps[0:2] + ps[4:6], 32), glue(ps[2:4] + ps[6:8], 32)
        return glue(ps[::2], 32)

    def shift_words(self, a, b, kind):
        out = []
        for k in (0, 2):
            n, x = cut(a, 32)[k] & 31, cut(b, 32)[k]
            out.append(sg((x << n, 0, x >> n, sg(x, 32) >> n)[kind], 32))
        return glue(out, 64)

    def divide_words(self, a, b, unsigned):
        rows = [divide(a >> k & M32, b >> k & M32, True) if unsigned else divide(sg(a >> k, 32), sg(b >> k, 32))
                for k in (0, 64)]
        self.lo = glue([sg(q, 32) for q, _ in rows], 64)
        self.hi = glue([sg(r, 32) for _, r in rows], 64)

    def mmi2(self, h, a, b):
        x, y = cut(a, 16), cut(b, 16)
        if h in (0, 4, 12):
            return self.wide(a, b, False, {0: 1, 4: -1, 12: 0}[h])
        if h in (2, 3):
            return self.shift_words(a, b, 0 if h == 2 else 2)
        if h in (8, 9):
            return self.hi if h == 8 else self.lo
        if h == 10:
            return glue([v for pair in zip(y[:4], x[4:]) for v in pair], 16)
        if h == 13:
            return self.divide_words(a, b, False)
        if h == 14:
            return (a & M64) << 64 | b & M64
        if h in (16, 20, 28):
            return self.halves(a, b, {16: 1, 20: -1, 28: 0}[h])
        if h in (18, 19):
            return a & b if h == 18 else a ^ b
        if h in (26, 27):
            order = (2, 1, 0, 3, 6, 5, 4, 7) if h == 26 else (3, 2, 1, 0, 7, 6, 5, 4)
            return glue([y[k] for k in order], 16)
        if h == 29:
            rows = [divide(p, sg(b, 16)) for p in scut(a, 32)]
            self.lo, self.hi = glue([q for q, _ in rows], 32), glue([r for _, r in rows], 32)
            return None
        if h in (30, 31):
            z = cut(b, 32)
            return glue([z[k] for k in ((2, 1, 0, 3) if h == 30 else (1, 2, 0, 3))], 32)
        raise Fault("MMI instruction outside the model")

    def mmi3(self, h, a, b):
        x, y = cut(a, 16), cut(b, 16)
        if h in (0, 12):
            return self.wide(a, b, True, int(h == 0))
        if h == 3:
            return self.shift_words(a, b, 3)
        if h == 8:
            self.hi = a
        elif h == 9:
            self.lo = a
        elif h == 10:
            return glue([v for pair in zip(y[::2], x[::2]) for v in pair], 16)
        elif h == 13:
            self.divide_words(a, b, True)
        elif h == 14:
            return b >> 64 << 64 | a >> 64
        elif h in (18, 19):
            return a | b if h == 18 else ~(a | b) & M128
        elif h == 26:
            return glue([y[k] for k in (0, 2, 1, 3, 4, 6, 5, 7)], 16)
        elif h == 27:
            return glue([y[0]]*4 + [y[4]]*4, 16)
        elif h == 30:
            z = cut(b, 32)
            return glue([z[0], z[2], z[1], z[3]], 32)
        else:
            raise Fault("MMI instruction outside the model")
        return None
