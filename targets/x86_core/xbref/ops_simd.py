"""Wide integer lanes and exact, independently rounded floating-point stages."""
from . import ops_sse, x87
from .machine import Fault, op
from .ops_mmx import join, sat, signed, split128

WIDTH = dict(b=8, w=16, d=32, q=64)
WIDEN = ["pmov" + ext + pair for ext in ("sx", "zx") for pair in ("bw", "bd", "bq", "wd", "wq", "dq")]
MINMAX = [kind+t for kind in ("pmin", "pmax") for t in ("sb", "sd", "uw", "ud")]


def source(m, operand):
    if operand[0] == "x":
        return join(m.xmm[operand[1]], 32)
    if operand[5] == 128 and m.ea(operand) & 15:
        raise Fault("unaligned SIMD operand", m.ea(operand))
    return m.get(operand)


@op(*WIDEN, *MINMAX, "pmaddubsw", "packusdw", "pmuldq", "pcmpeqq", "pcmpgtq",
    "pblendvb", "blendvps", "blendvpd", "pblendw", "blendps", "blendpd",
    "pextrb", "pextrd", "extractps", "insertps")
def integer(m, ins):
    d, s, *rest = ins.ops
    mn, i = ins.mn, rest[0][1] if rest else 0
    b = source(m, s)
    if d[0] != "x":
        lanes = split128(b, 8 if mn == "pextrb" else 32)
        m.put(d, lanes[i % len(lanes)])
        return
    a = source(m, d)
    if mn in WIDEN:
        n, w = map(WIDTH.get, mn[-2:])
        data = split128(b, n)[:128//w]
        if "sx" in mn:
            data = [signed(v, n) for v in data]
    elif mn in MINMAX:
        w = WIDTH[mn[-1]]
        fn = min if mn.startswith("pmin") else max
        key = (lambda v: signed(v, w)) if mn[-2] == "s" else None
        data = [fn(x, y, key=key) for x, y in zip(split128(a, w), split128(b, w))]
    elif mn == "pmaddubsw":
        w = 16
        p = [x*signed(y, 8) for x, y in zip(split128(a, 8), split128(b, 8))]
        data = [sat(x+y, -32768, 32767) for x, y in zip(p[::2], p[1::2])]
    elif mn == "packusdw":
        w = 16
        data = [sat(signed(x, 32), 0, 65535) for x in split128(a, 32)+split128(b, 32)]
    elif mn == "pmuldq":
        w = 64
        data = [signed(x, 32)*signed(y, 32) for x, y in zip(split128(a, 32)[::2], split128(b, 32)[::2])]
    elif mn in ("pcmpeqq", "pcmpgtq"):
        w = 64
        data = [-int(x == y if mn == "pcmpeqq" else signed(x, w) > signed(y, w))
                for x, y in zip(split128(a, w), split128(b, w))]
    elif mn == "insertps":
        w = 32
        data = split128(a, w)
        data[i >> 4 & 3] = split128(b, w)[i >> 6 if s[0] == "x" else 0]
        data = [0 if i & (1 << j) else x for j, x in enumerate(data)]
    else:
        w = {"b": 8, "w": 16, "s": 32, "d": 64}[mn[-1]]
        if "v" in mn:
            i = join([v >> (w-1) for v in split128(join(m.xmm[0], 32), w)], 1)
        data = [y if i & (1 << j) else x for j, (x, y) in enumerate(zip(split128(a, w), split128(b, w)))]
    m.xmm[d[1]], m.xorg[d[1]] = split128(join(data, w), 32), None


@op("haddpd", "hsubpd", "hsubps", "addsubps", "addsubpd", "roundps", "roundpd", "roundss", "roundsd", "dpps", "dppd")
def floating(m, ins):
    d, s, *rest = ins.ops
    mn, imm = ins.mn, rest[0][1] if rest else 0
    w = 32 if mn.endswith("s") else 64
    a, b = (split128(source(m, o), w) for o in (d, s))
    flags = 0

    def calc(kind, x, y):
        nonlocal flags
        v, raised = ops_sse._lane(kind+mn[-2:], x, y, m.mxcsr, 0)
        flags |= raised
        return v

    if mn.startswith("round"):
        fmt = x87.F32 if w == 32 else x87.F64
        rc = (m.mxcsr >> 13 if imm & 4 else imm) & 3
        result = a.copy()
        for j in range(1 if mn[-2] == "s" else len(a)):
            v, _ = ops_sse._input(b[j], fmt, m.mxcsr)
            rounded, raised, _ = x87.rndint(v, rc)
            result[j] = x87.to_ieee(rounded, fmt, rc)[0]
            flags |= raised & (~32 if imm & 8 else ~0)
    elif mn.startswith("dp"):
        p = [calc("mul", x, y) if imm & (16 << j) else 0 for j, (x, y) in enumerate(zip(a, b))]
        total = calc("add", p[0], p[1])
        if w == 32:
            total = calc("add", total, calc("add", p[2], p[3]))
        result = [total if imm & (1 << j) else 0 for j in range(len(a))]
    elif mn.startswith("addsub"):
        result = [calc("add" if j % 2 else "sub", x, y) for j, (x, y) in enumerate(zip(a, b))]
    else:
        result = [calc(mn[1:4], x, y) for x, y in zip((a+b)[::2], (a+b)[1::2])]
    if flags & 1 and not m.mxcsr & 128:
        flags &= ~32
    m.mxcsr |= flags
    if flags & ~(m.mxcsr >> 7):
        raise Fault("unmasked SIMD exception")
    m.xmm[d[1]], m.xorg[d[1]] = split128(join(result, w), 32), None
