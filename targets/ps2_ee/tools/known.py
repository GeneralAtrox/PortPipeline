"""The reference against answers known without it: a program's own C library and vector functions, run whole.

    py -3.12 targets/ps2_ee/tools/known.py PROGRAM.ELF [--rounds 40]

The compiler's libraries use the 128-bit instructions for strings and memory, 64-bit integers for software doubles and
long division, and VU0 for matrices, and what each must return is ordinary arithmetic. The program needs symbols."""
import argparse
from collections import Counter
import math
from pathlib import Path
import random
import struct
import sys

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))

from targets.ps2_ee import ee_compare, ee_image  # noqa: E402
from targets.ps2_ee.eeref.cpu import CPU  # noqa: E402
from targets.ps2_ee.eeref.memory import Memory  # noqa: E402

A, B, C, STACK, RETURN = 0x01000000, 0x01010000, 0x01020000, 0x01f00000, 0x01fffff0
M64 = (1 << 64) - 1


def bits(x):
    return struct.unpack("<I", struct.pack("<f", x))[0]


def real(b):
    return struct.unpack("<f", struct.pack("<I", b & 0xffffffff))[0]


def wide(x):
    return struct.unpack("<Q", struct.pack("<d", x))[0]


def signed(v, n=64):
    v &= (1 << n) - 1
    return v - (1 << n) if v >> n-1 else v


class Machine:
    def __init__(self, image, gp, seed):
        self.image, self.gp, self.seed, self.names = image, gp, seed, Counter()

    def call(self, start, *args, floats=(), data=()):
        c = CPU(Memory(self.image, self.seed), start)
        c.r = [0]*32
        for i, v in enumerate(args):
            c.r[4+i] = v & M64
        for i, v in enumerate(floats):
            c.f[12+i] = bits(v)
        c.r[28], c.r[29], c.r[31] = signed(self.gp, 32) & M64, STACK, RETURN
        for at, raw in data:
            c.memory.now.update(enumerate(raw, at))
        for _ in range(200000):
            if c.pc == RETURN:
                return c
            c.step()
        raise ValueError("does not return")


def raw(c, at, n):
    return bytes(c.memory.fetch_byte(at + i) for i in range(n))


def vectors(c, at, n):
    return [real(x) for x in struct.unpack(f"<{4*n}I", raw(c, at, 16*n))]


def text(rnd, n):
    return bytes(rnd.randrange(1, 256) for _ in range(n))


def strings(m, rnd, at):
    s, t = text(rnd, rnd.randrange(70)), text(rnd, rnd.randrange(70))
    if rnd.random() < .5:
        t = s[:rnd.randrange(len(s) + 1)] + t[:rnd.randrange(3)]
    p, q, n = A + rnd.randrange(16), B + rnd.randrange(16), rnd.randrange(80)
    sz, tz = s + b"\0", t + b"\0"
    two, low = [(p, sz), (q, tz)], lambda c: c.r[2] & 0xffffffff
    order = lambda c: (signed(low(c), 32) > 0) - (signed(low(c), 32) < 0)     # noqa: E731
    compare = lambda x, y: (x > y) - (x < y)                                  # noqa: E731
    long, other = text(rnd, 96), text(rnd, 96)
    pair = [(p, long), (q, other)]
    yield "strlen", lambda f: low(m.call(f, p, data=two)) == len(s)
    yield "strcpy", lambda f: raw(m.call(f, p, q, data=two), p, len(tz)) == tz
    yield "strcat", lambda f: raw(m.call(f, p, q, data=two), p, len(s) + len(tz)) == s + tz
    yield "strcmp", lambda f: order(m.call(f, p, q, data=two)) == compare(sz, tz)
    yield "strncmp", lambda f: order(m.call(f, p, q, n, data=two)) == compare(sz[:n], tz[:n])
    yield "memcpy", lambda f: raw(m.call(f, p, q, n, data=pair), p, 96) == other[:n] + long[n:]
    yield "memmove", lambda f: raw(m.call(f, p + 5, p, n, data=pair), p + 5, 91) == long[:n] + long[5+n:]
    yield "memset", lambda f: raw(m.call(f, p, 0xa5, n, data=pair), p, 96) == b"\xa5"*n + long[n:]
    yield "memcmp", lambda f: order(m.call(f, p, q, n, data=[(p, long), (q, long[:n//2] + other)])) == compare(
        long[:n], (long[:n//2] + other)[:n])
    found = long.find(other[0], 0, n)
    yield "memchr", lambda f: low(m.call(f, p, other[0], n, data=pair)) == (0 if found < 0 else p + found)


def numbers(m, rnd, at):
    a, b = (rnd.getrandbits(64) >> rnd.randrange(64) for _ in range(2))
    b = b or 3
    x, y = signed(a), signed(b)
    q = abs(x) // abs(y) * (1 if (x < 0) == (y < 0) else -1)
    get = lambda f, *v: m.call(f, *v).r[2] & M64                              # noqa: E731
    yield "__muldi3", lambda f: get(f, a, b) == a*b & M64
    yield "__divdi3", lambda f: get(f, a, b) == q & M64
    yield "__moddi3", lambda f: get(f, a, b) == x - q*y & M64
    yield "__udivdi3", lambda f: get(f, a, b) == a // b
    yield "__umoddi3", lambda f: get(f, a, b) == a % b
    d, e = (rnd.uniform(-1, 1) * 2.0**rnd.randrange(-40, 40) for _ in range(2))
    # Sony's software doubles cut the last bit where IEEE rounds.
    yield "dpadd", lambda f: wide(d + e) - get(f, wide(d), wide(e)) in (0, 1)
    yield "dpsub", lambda f: wide(d - e) - get(f, wide(d), wide(e)) in (0, 1)
    yield "dpmul", lambda f: wide(d * e) - get(f, wide(d), wide(e)) in (0, 1)
    yield "dpdiv", lambda f: wide(d / e) - get(f, wide(d), wide(e)) in (0, 1)
    u, v = rnd.uniform(-6, 6), rnd.uniform(.01, 900)
    near = lambda f, want, *w: abs(real(m.call(f, floats=w).f[0]) - want) <= 2e-6*max(1, abs(want))   # noqa: E731
    yield "sinf", lambda f: near(f, math.sin(u), u)
    yield "cosf", lambda f: near(f, math.cos(u), u)
    yield "tanf", lambda f: near(f, math.tan(u/5), u/5)
    yield "sqrtf", lambda f: near(f, math.sqrt(v), v)
    yield "floorf", lambda f: near(f, math.floor(u), u)
    yield "fabsf", lambda f: near(f, abs(u), u)


def matrices(m, rnd, at):
    """The VU0 vector library, found by the end of its names. A matrix is four vectors; the vector multiplies them."""
    a, b, v, w = ([rnd.uniform(-9, 9) for _ in range(n)] for n in (16, 16, 4, 4))
    pack = lambda xs: struct.pack(f"<{len(xs)}f", *xs)                        # noqa: E731
    data = [(A, bytes(64)), (B, pack(a)), (C, pack(b))]
    line = [(A, bytes(16)), (B, pack(v)), (C, pack(w))]
    apply = lambda p, q: [sum(p[4*i+k]*q[i] for i in range(4)) for k in range(4)]   # noqa: E731

    def same(got, want):
        return all(abs(real(bits(g)) - x) <= 4e-5*max(1, abs(x)) for g, x in zip(got, want, strict=True))
    yield "0ApplyMatrix", lambda f: same(vectors(m.call(f, A, B, C, data=[data[1], line[2]]), A, 1), apply(a, w))
    yield "0MulMatrix", lambda f: same(vectors(m.call(f, A, B, C, data=data), A, 4),
                                       sum((apply(a, b[4*k:4*k+4]) for k in range(4)), []))
    yield "0TransposeMatrix", lambda f: same(vectors(m.call(f, A, B, data=data), A, 4),
                                             [a[4*k+i] for i in range(4) for k in range(4)])
    yield "0AddVector", lambda f: same(vectors(m.call(f, A, B, C, data=line), A, 1), [x + y for x, y in zip(v, w)])
    yield "0SubVector", lambda f: same(vectors(m.call(f, A, B, C, data=line), A, 1), [x - y for x, y in zip(v, w)])
    yield "0MulVector", lambda f: same(vectors(m.call(f, A, B, C, data=line), A, 1), [x * y for x, y in zip(v, w)])
    dot = sum(x*y for x, y in zip(v[:3], w[:3]))
    yield "0InnerProduct", lambda f: same([real(m.call(f, B, C, data=line).f[0])], [dot])
    cross = [v[1]*w[2] - v[2]*w[1], v[2]*w[0] - v[0]*w[2], v[0]*w[1] - v[1]*w[0]]
    yield "0OuterProduct", lambda f: same(vectors(m.call(f, A, B, C, data=line), A, 1)[:3], cross)
    size = math.sqrt(sum(x*x for x in v[:3]))
    yield "0Normalize", lambda f: same(vectors(m.call(f, A, B, data=line), A, 1)[:3], [x/size for x in v[:3]])
    ints = lambda c: list(struct.unpack("<4i", raw(c, A, 16)))                # noqa: E731
    yield "0FTOI4Vector", lambda f: ints(m.call(f, A, B, data=line)) == [int(real(bits(x))*16) for x in v]
    yield "0FTOI0Vector", lambda f: ints(m.call(f, A, B, data=line)) == [int(real(bits(x))) for x in v]


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("program", type=Path)
    p.add_argument("--rounds", type=int, default=40)
    args = p.parse_args()
    image = ee_image.load(args.program)
    gp, good, bad = ee_compare.find_gp(image), Counter(), Counter()
    places = {n: a for a, _, n in image.symbols}
    for k in range(args.rounds):
        rnd, m = random.Random(k), Machine(image, gp, k)
        for group in (strings, numbers, matrices):
            for name, holds in group(m, rnd, places):
                at = places.get(name) if name[0] != "0" else next((a for n, a in places.items() if n.endswith(name)), None)
                if at is not None:
                    (good if holds(at) else bad)[name.lstrip("0")] += 1
    print(f"{args.program.name}: {len(good | bad)} library functions, {good.total()} answers right, {bad.total()} wrong {dict(bad)}")
    return bool(bad)


if __name__ == "__main__":
    raise SystemExit(main())
