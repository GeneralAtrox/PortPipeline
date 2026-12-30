"""xbref: the MMX instructions, the Pentium III's integer additions to them and the SSE1 conversions between xmm and
mm. Written from the Intel reference on lists of lanes, deliberately not in the shape of the lifter's C helpers
(runtime/xb_mmx.h), so the two can disagree.
The register model is the processor's: mm n is the significand of x87 physical register n (m.fst[n] = (se, sig)).
Any MMX instruction but emms makes TOP 0 and every register valid; a write to mm n sets its se to 0xFFFF; emms marks
every register empty. cvtpi2ps from memory touches no x87 state. No MMX instruction changes EFLAGS."""
from . import ops_sse
from .machine import M32, STATUS, Fault, op

M64 = (1 << 64) - 1


def split(v, w):
    return [v >> i & ((1 << w) - 1) for i in range(0, 64, w)]


def join(xs, w):
    return sum((x & ((1 << w) - 1)) << (w * i) for i, x in enumerate(xs))


def signed(x, w):
    return x - (1 << w) if x >> (w - 1) else x


def sat(v, lo, hi):
    return max(lo, min(hi, v))


def _string(m, a, b, ctrl):
    w = 16 if ctrl & 1 else 8
    n = 128 // w
    def chars(v):
        v = [signed(x, w) if ctrl & 2 else x for x in split128(v, w)]
        return v[:v.index(0)] if 0 in v else v
    x, y = chars(a), chars(b)
    hit = set()
    for j in range(n):
        if ctrl & 12 == 0:
            yes = j < len(y) and y[j] in x
        elif ctrl & 12 == 4:
            yes = j < len(y) and any(l <= y[j] <= h for l, h in zip(x[::2], x[1::2]))
        elif ctrl & 12 == 8:
            yes = x[j:j+1] == y[j:j+1]
        else:
            yes = x[:n-j] == y[j:j+len(x)]
        if yes:
            hit.add(j)
    if ctrl & 16:
        hit ^= set(range(len(y) if ctrl & 32 else n))
    m.r[1], m.org[1] = (max if ctrl & 64 else min)(hit, default=n), None
    m.zf, m.sf, m.cf, m.of = int(len(y) < n), int(len(x) < n), int(bool(hit)), int(0 in hit)
    m.pf = m.af = 0
    m.undef &= ~STATUS


def split128(v, w):
    return split(v & M64, w) + split(v >> 64, w)


def _horizontal(mn, a, b, lanes):
    if mn == "pshufb":
        data, selectors = lanes(a, 8), lanes(b, 8)
        return join([0 if c >= 128 else data[c % len(data)] for c in selectors], 8)
    words = lanes(a, 16) + lanes(b, 16)
    return join([x + y for x, y in zip(words[::2], words[1::2])], 16)


@op("pshufb", "phaddw")
def _ssse3(m, ins):
    d, s = ins.ops
    if d[0] == "x":
        return _xmm(m, ins)
    set_mm(m, d, _horizontal(ins.mn, mm(m, d), source(m, s), split))


@op("movmskpd", "pinsrd", "ptest", "pmovsxbd", "pmovzxbd", "movdqa", "movdqu", "movntdq", "pshufd", "pshuflw", "pshufhw", "pslldq", "psrldq", "pmulld",
    "pmuludq", "punpcklqdq", "punpckhqdq", "paddq", "psubq", "pinsrb", "pcmpistri", "palignr")
def _xmm(m, ins):
    mn, (d, s) = ins.mn, ins.ops[:2]
    i = ins.ops[2][1] if len(ins.ops) == 3 else 0
    for o in (d, s):
        if o[0] == "m" and o[5] == 128 and mn not in ("movdqu", "pcmpistri") and m.ea(o) & 15:
            raise Fault("unaligned SSE2 operand", m.ea(o), "read" if o is s else "write")
    b = join(m.xmm[s[1]], 32) if s[0] == "x" else s[1] if s[0] == "i" else m.get(s)
    if d[0] == "m":
        if mn == "pextrw":
            b = split128(b, 16)[i & 7]
        m.store(m.ea(d), d[5] // 8, b)
        return
    if d[0] == "r":
        v = b & M32
        if mn == "movmskpd":
            v = join([x >> 63 for x in split128(b, 64)], 1)
        if mn == "pmovmskb":
            v = join([c >> 7 for c in split128(b, 8)], 1)
        if mn == "pextrw":
            v = split128(b, 16)[i & 7]
        m.put(d, v)
        return
    a = join(m.xmm[d[1]], 32)
    if mn.startswith("mov"):
        v = b & M64 if mn == "movq" else b
    elif mn == "pcmpistri":
        return _string(m, a, b, i)
    elif mn == "ptest":
        m.cf, m.zf = int((~a & b) == 0), int((a & b) == 0)
        m.af = m.pf = m.sf = m.of = 0
        m.undef &= ~STATUS
        return
    elif mn in ("phaddw", "pshufb"):
        v = _horizontal(mn, a, b, split128)
    elif mn in ("pmovsxbd", "pmovzxbd"):
        v = join([signed(x, 8) if mn == "pmovsxbd" else x for x in split(b, 8)[:4]], 32)
    elif mn in ("pinsrw", "pinsrb", "pinsrd"):
        w = LANES[mn[-1]]
        words = split128(a, w)
        words[i % len(words)] = b
        v = join(words, w)
    elif mn in ("psrldq", "pslldq"):
        v = a >> (8*b) if mn == "psrldq" else a << (8*b)
    elif mn == "palignr":
        v = (a << 128 | b) >> (i*8)
    elif mn.startswith("pshuf"):
        w = 32 if mn == "pshufd" else 16
        k = 4 if mn == "pshufhw" else 0
        parts = split128(b, w)
        parts[k:k+4] = [parts[k + (i >> (j*2) & 3)] for j in range(4)]
        v = join(parts, w)
    elif mn in LANEWISE:
        w = LANES[mn[-1]]
        v = join(map(LANEWISE[mn], split128(a, w), split128(b, w)), w)
    elif mn in SHIFTS:
        kind, w = SHIFTS[mn]
        n = min(b & M64, w)
        v = join([signed(t, w) >> n if kind == "a" else t << n if kind == "l" else t >> n
                  for t in split128(a, w)], w)
    elif mn.startswith("punpck"):
        w, high = UNPACK.get(mn, (64, mn == "punpckhqdq"))
        v = join([t for p in zip(split(a >> (64*high), w), split(b >> (64*high), w)) for t in p], w)
    elif mn.startswith("pack"):
        w = 32 if mn == "packssdw" else 16
        h = w // 2
        low = 0 if mn == "packuswb" else -(1 << (h-1))
        v = join([sat(signed(t, w), low, low+(1 << h)-1) for t in split128(a, w)+split128(b, w)], h)
    elif mn == "pmaddwd":
        p = [signed(u, 16)*signed(y, 16) for u,y in zip(split128(a, 16), split128(b, 16))]
        v = join([u+y for u,y in zip(p[::2], p[1::2])], 32)
    elif mn == "psadbw":
        p = [abs(u-y) for u,y in zip(split128(a, 8), split128(b, 8))]
        v = join([sum(p[:8]), sum(p[8:])], 64)
    elif mn in ("pmulld", "pmuludq", "paddq", "psubq"):
        w = 32 if mn == "pmulld" else 64
        v = join([u+y if mn == "paddq" else u-y if mn == "psubq" else (u & M32)*(y & M32)
                  for u,y in zip(split128(a, w), split128(b, w))], w)
    else:
        v = {"pand": a & b, "pandn": ~a & b, "por": a | b, "pxor": a ^ b}[mn]
    m.xmm[d[1]], m.xorg[d[1]] = split128(v, 32), None


def touch(m):
    m.ftop, m.fempty = 0, 0


def mm(m, o):
    return m.fst[o[1]][1]


def set_mm(m, o, v):
    m.fst[o[1]] = (0xFFFF, v & M64)
    touch(m)


def source(m, o):
    if o[0] == "q":
        return mm(m, o)
    return m.load(m.ea(o), o[5] // 8)


def _arith(kind, w):
    lo, hi = -(1 << (w - 1)), (1 << (w - 1)) - 1
    top = (1 << w) - 1

    def f(x, y):
        sx, sy = signed(x, w), signed(y, w)
        return {"padd": lambda: x + y, "psub": lambda: x - y,
                "padds": lambda: sat(sx + sy, lo, hi), "psubs": lambda: sat(sx - sy, lo, hi),
                "paddus": lambda: min(x + y, top), "psubus": lambda: max(x - y, 0),
                "pcmpeq": lambda: top if x == y else 0, "pcmpgt": lambda: top if sx > sy else 0,
                "pmull": lambda: sx * sy, "pmulh": lambda: (sx * sy) >> w, "pmulhu": lambda: (x * y) >> w,
                "pavg": lambda: (x + y + 1) >> 1, "pminu": lambda: min(x, y), "pmaxu": lambda: max(x, y),
                "pmins": lambda: x if sx < sy else y, "pmaxs": lambda: x if sx > sy else y}[kind]()
    return f


LANES = {"b": 8, "w": 16, "d": 32}
LANEWISE = {n + s: _arith(n, LANES[s]) for n, ss in (
    ("padd", "bwd"), ("psub", "bwd"), ("padds", "bw"), ("psubs", "bw"), ("paddus", "bw"), ("psubus", "bw"),
    ("pcmpeq", "bwd"), ("pcmpgt", "bwd"), ("pmull", "w"), ("pmulh", "w"), ("pmulhu", "w"), ("pavg", "bw"),
    ("pminu", "b"), ("pmaxu", "b"), ("pmins", "w"), ("pmaxs", "wd")) for s in ss}


LANEWISE["pabsd"] = lambda x, y: abs(signed(y, 32))


@op(*LANEWISE)
def _lanewise(m, ins):
    d, s = ins.ops
    if d[0] == "x":
        return _xmm(m, ins)
    w = LANES[ins.mn[-1]]
    f = LANEWISE[ins.mn]
    b = source(m, s)
    set_mm(m, d, join([f(x, y) for x, y in zip(split(mm(m, d), w), split(b, w))], w))


@op("pand", "pandn", "por", "pxor")
def _logic(m, ins):
    d, s = ins.ops
    if d[0] == "x":
        return _xmm(m, ins)
    a, b = mm(m, d), source(m, s)
    set_mm(m, d, {"pand": a & b, "pandn": ~a & b, "por": a | b, "pxor": a ^ b}[ins.mn])


SHIFTS = {"psrlw": ("r", 16), "psrld": ("r", 32), "psrlq": ("r", 64), "psraw": ("a", 16), "psrad": ("a", 32),
          "psllw": ("l", 16), "pslld": ("l", 32), "psllq": ("l", 64)}


@op(*SHIFTS)
def _shift(m, ins):
    d, s = ins.ops
    if d[0] == "x":
        return _xmm(m, ins)
    kind, w = SHIFTS[ins.mn]
    n = s[1] if s[0] == "i" else source(m, s)
    out = []
    for x in split(mm(m, d), w):
        if kind == "a":
            out.append(signed(x, w) >> min(n, w - 1))
        elif n >= w:
            out.append(0)
        else:
            out.append(x >> n if kind == "r" else x << n)
    set_mm(m, d, join(out, w))


@op("packsswb", "packssdw", "packuswb")
def _pack(m, ins):
    if any(o[0] == "x" for o in ins.ops):
        return _xmm(m, ins)
    d, s = ins.ops
    w = 32 if ins.mn == "packssdw" else 16
    h = w // 2
    lo, hi = (0, (1 << h) - 1) if ins.mn == "packuswb" else (-(1 << (h - 1)), (1 << (h - 1)) - 1)
    xs = split(mm(m, d), w) + split(source(m, s), w)
    set_mm(m, d, join([sat(signed(x, w), lo, hi) for x in xs], h))


UNPACK = {"punpcklbw": (8, 0), "punpcklwd": (16, 0), "punpckldq": (32, 0), "punpckhbw": (8, 1), "punpckhwd": (16, 1),
          "punpckhdq": (32, 1)}


@op(*UNPACK)
def _unpack(m, ins):
    d, s = ins.ops
    if d[0] == "x":
        return _xmm(m, ins)
    w, high = UNPACK[ins.mn]
    a, b = split(mm(m, d), w), split(source(m, s), w)
    n = len(a) // 2
    a, b = (a[n:], b[n:]) if high else (a[:n], b[:n])
    set_mm(m, d, join([x for pair in zip(a, b) for x in pair], w))


@op("pmaddwd")
def _pmaddwd(m, ins):
    d, s = ins.ops
    if d[0] == "x":
        return _xmm(m, ins)
    p = [signed(x, 16) * signed(y, 16) for x, y in zip(split(mm(m, d), 16), split(source(m, s), 16))]
    set_mm(m, d, join([p[0] + p[1], p[2] + p[3]], 32))


@op("psadbw")
def _psadbw(m, ins):
    if any(o[0] == "x" for o in ins.ops):
        return _xmm(m, ins)
    d, s = ins.ops
    set_mm(m, d, sum(abs(x - y) for x, y in zip(split(mm(m, d), 8), split(source(m, s), 8))))


@op("pshufw")
def _pshufw(m, ins):
    d, s, i = ins.ops
    b = split(source(m, s), 16)
    set_mm(m, d, join([b[i[1] >> (2 * k) & 3] for k in range(4)], 16))


@op("movq", "movd")
def _mov(m, ins):
    d, s = ins.ops
    if d[0] == "x" or s[0] == "x":
        return _xmm(m, ins)
    if d[0] == "q":
        set_mm(m, d, m.get(s) if s[0] in ("r", "m") and ins.mn == "movd" else source(m, s))
    else:
        v = mm(m, s)
        touch(m)
        if ins.mn == "movq":
            m.store(m.ea(d), 8, v)
        else:
            m.put(d, v & M32)


@op("emms")
def _emms(m, ins):
    m.fempty = 0xFF


@op("pextrw")
def _pextrw(m, ins):
    if any(o[0] == "x" for o in ins.ops):
        return _xmm(m, ins)
    d, s, i = ins.ops
    v = split(mm(m, s), 16)[i[1] & 3]
    touch(m)
    m.put(d, v)


@op("pinsrw")
def _pinsrw(m, ins):
    if any(o[0] == "x" for o in ins.ops):
        return _xmm(m, ins)
    d, s, i = ins.ops
    ws = split(mm(m, d), 16)
    ws[i[1] & 3] = m.get(s) & 0xFFFF
    set_mm(m, d, join(ws, 16))


@op("pmovmskb")
def _pmovmskb(m, ins):
    if any(o[0] == "x" for o in ins.ops):
        return _xmm(m, ins)
    d, s = ins.ops
    v = sum((x >> 7) << k for k, x in enumerate(split(mm(m, s), 8)))
    touch(m)
    m.put(d, v)


@op("maskmovq")
def _maskmovq(m, ins):
    d, s = ins.ops
    data, mask = split(mm(m, d), 8), split(mm(m, s), 8)
    for k in range(8):
        if mask[k] >> 7:
            m.store((m.r[7] + k) & M32, 1, data[k])
    touch(m)


@op("cvtpi2ps")
def _cvtpi2ps(m, ins):
    d, s = ins.ops
    lo, hi = split(source(m, s), 32)
    m.xmm[d[1]][0], m.xmm[d[1]][1], m.xorg[d[1]] = ops_sse.from_int(lo), ops_sse.from_int(hi), None
    if s[0] == "q":
        touch(m)


@op("cvtps2pi", "cvttps2pi")
def _cvtps2pi(m, ins):
    d, s = ins.ops
    xs = ops_sse.lanes(m, s, (0, 1))
    ops_sse.mark(m, *xs)
    r = [ops_sse.to_int(x, ins.mn == "cvttps2pi") for x in xs]
    if 0x80000000 in r:
        m.q.add("convert-range")
    set_mm(m, d, join(r, 32))
