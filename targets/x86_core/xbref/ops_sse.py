"""xbref: the SSE1 instructions, bit-exact, from the Intel reference and IEEE 754 (fpx.py: exact rationals, one
rounding). The processor's own rules are written here independently of the translator's runtime: a NaN operand
comes back quieted, the first operand's before the second's; an invalid operation gives 0xFFC00000; min and max
return the second operand when either is a NaN or both are zero; a conversion that does not fit gives 0x80000000.
Wide floating-point operations use the integer kernels in x87.py and guest MXCSR."""
from fractions import Fraction

from . import fpx, x87
from .machine import Fault, AF, CF, M32, OF, PF, SF, STATUS, ZF, op

QNAN, INF = 0xFFC00000, 0x7F800000


def isnan(u):
    return (u & 0x7FFFFFFF) > INF


def value(u):
    """A finite pattern's exact signed value."""
    s, _, q = fpx.unpack(u)
    return -q if s else q


def _calc(kind, a, b, fmt, rc):
    """Evaluate binary operations with unbounded integer significands, rounding once to the target."""
    x, y = x87.cls(a), x87.cls(b)
    if kind == "sqrt":
        raw, flags, _ = x87.sqrt(b, fmt[0], rc)
    elif x87.isnan(x[0]) or x87.isnan(y[0]):
        raw = a if x87.isnan(x[0]) else b
        flags = int("s" in (x[0], y[0]))
    else:
        if kind == "sub":
            y = (y[0], y[1] ^ 1, *y[2:])
        t = x87.KERNEL[kind](x, y, rc)
        if t[0] == "f":
            k = x87.fit(t[1], *t[2:], fmt[0], rc, fmt)
            return x87.enc(t[1], k, fmt), k[3]
        raw, flags, _ = x87.finish(t, fmt[0], rc)
    bits, extra, _ = x87.to_ieee(raw, fmt, rc)
    return bits, flags | extra


def arith(kind, a, b):
    return _calc(kind, x87.from_ieee(a, x87.F32)[0], x87.from_ieee(b, x87.F32)[0], x87.F32, 0)[0]


def sqrt(a):
    return arith("sqrt", 0, a)


def order(a, b):
    """-1, 0, 1, or None when unordered."""
    if isnan(a) or isnan(b):
        return None
    x, y = (float("inf") * (-1 if u >> 31 else 1) if u & 0x7FFFFFFF == INF else value(u) for u in (a, b))
    return (x > y) - (x < y)


def minmax(kind, a, b):
    o = order(a, b)
    return a if o is not None and o == (-1 if kind == "min" else 1) else b


def to_int(a, truncate):
    s, k, q = fpx.unpack(a)
    if k != "num":
        return 0x80000000
    v = -q if s else q
    n = int(v) if truncate else round(v)  # round(): ties to even
    return n & M32 if -(1 << 31) <= n < (1 << 31) else 0x80000000


def from_int(v):
    n = v - (1 << 32) if v >> 31 else v
    return fpx.pack(1 if n < 0 else 0, Fraction(abs(n)))


SCALAR = {"add": lambda a, b: arith("add", a, b), "sub": lambda a, b: arith("sub", a, b),
          "mul": lambda a, b: arith("mul", a, b), "div": lambda a, b: arith("div", a, b),
          "min": lambda a, b: minmax("min", a, b), "max": lambda a, b: minmax("max", a, b),
          "sqrt": lambda a, b: sqrt(b)}
EDGE_VALUES = (("snan", 0x7FA00001), ("inf", INF), ("zero", 0x80000000), ("big", 0x4F000000), ("neg", 0xC1200000))


def mark(m, *vals):
    """Note the float cases this run met that Ghidra's model does not follow the processor on (a Q line)."""
    for u in vals:
        if isnan(u):
            m.q.add("nan")
        elif u & 0x7F800000 == 0 and u & 0x7FFFFF:
            m.q.add("denormal")


def lanes(m, o, ks):
    if o[0] == "x":
        return [m.xmm[o[1]][k] for k in ks]
    a = m.ea(o)
    return [m.load((a + 4 * i) & M32, 4) for i in range(len(ks))]


def xslot(m, o):
    """The input lane 0 of operand o still holds, as a vector slot, or None."""
    if o[0] == "x":
        return m.xorg[o[1]]
    g = m.org32(o[:5] + (32,) + o[6:])
    return ("m", g[0][1], 4) if g and g[1] == 0 and g[0][0] == "m" else None


def probe(m, o, a, b=None):
    """Edges of a float source: special values, and equality with the other operand of a compare."""
    slot = xslot(m, o)
    for t, v in EDGE_VALUES + ((("eq", b), ("lt", arith("sub", b, 0x3F800000)), ("gt", arith("add", b, 0x3F800000)))
                               if b is not None and not isnan(b) else ()):
        key = (m.ins.addr, t)
        if a == v:
            m.goals.add(key)
        elif slot is not None and key not in m.covered:
            m.sugg.append((key, (slot, v)))


@op("movss", "movaps", "movups", "movlps", "movhps", "movsd", "movapd", "movupd", "movlpd", "movhpd")
def _mov(m, ins):
    d, s = ins.ops
    n = {"movss": 1, "movsd": 2}.get(ins.mn, 2 if ins.mn[3] in "lh" else 4)
    lo = 2 if ins.mn[3] == "h" else 0
    for o in (d, s):
        if o[0] == "m" and ins.mn == "movapd" and m.ea(o) & 15:
            raise Fault("unaligned movapd", m.ea(o))
    if d[0] == "x":
        v = lanes(m, s, range(n))
        if not lo:
            m.xorg[d[1]] = xslot(m, s)
        if ins.mn in ("movss", "movsd") and s[0] == "m":
            m.xmm[d[1]] = v + [0]*(4-n)
        else:
            m.xmm[d[1]][lo:lo+n] = v
    else:
        for i in range(n):
            m.store((m.ea(d) + 4*i) & M32, 4, m.xmm[s[1]][lo+i])


@op("movhlps", "movlhps")
def _movhl(m, ins):
    d, s = ins.ops[0][1], ins.ops[1][1]
    if ins.mn == "movhlps":
        m.xmm[d][0:2], m.xorg[d] = m.xmm[s][2:4], None
    else:
        m.xmm[d][2:4] = m.xmm[s][0:2]


@op("unpcklps", "unpckhps")
def _unpck(m, ins):
    d, s = ins.ops
    lo = 0 if ins.mn == "unpcklps" else 2
    if s[0] == "x":
        b = m.xmm[s[1]][lo:lo + 2]
    else:
        b = [m.load((m.ea(s) + 4 * (lo + i)) & M32, 4) for i in range(2)]
    a = m.xmm[d[1]]
    m.xmm[d[1]], m.xorg[d[1]] = [a[lo], b[0], a[lo + 1], b[1]], m.xorg[d[1]] if lo == 0 else None


@op("shufps")
def _shuf(m, ins):
    d, s, i = ins.ops[0], ins.ops[1], ins.ops[2][1]
    pick = (i & 3, (i >> 2) & 3, (i >> 4) & 3, i >> 6)
    a = m.xmm[d[1]]
    if s[0] == "x":
        b = m.xmm[s[1]]
    else:
        b = {k: m.load((m.ea(s) + 4 * k) & M32, 4) for k in sorted(set(pick[2:]))}
    m.xmm[d[1]], m.xorg[d[1]] = [a[pick[0]], a[pick[1]], b[pick[2]], b[pick[3]]], None


@op("andps", "andnps", "orps", "xorps", "andpd", "andnpd", "orpd", "xorpd")
def _logic(m, ins):
    d, s = ins.ops
    if ins.mn.endswith("pd") and s[0] == "m" and m.ea(s) & 15:
        raise Fault("unaligned SSE2 operand", m.ea(s))
    b, a = lanes(m, s, (0, 1, 2, 3)), m.xmm[d[1]]
    f = {"andps": lambda x, y: x & y, "andnps": lambda x, y: ~x & y & M32, "orps": lambda x, y: x | y,
         "xorps": lambda x, y: x ^ y}[ins.mn[:-1] + "s"]
    m.xmm[d[1]], m.xorg[d[1]] = [f(x, y) for x, y in zip(a, b)], None


def _arith(m, ins):
    d, s = ins.ops
    if ins.mn[:3] in ("min", "max"):
        m.q.add("minmax")
        return _single(m, ins)
    f = SCALAR[ins.mn[:-2]]
    ks = (0,) if ins.mn.endswith("ss") else (0, 1, 2, 3)
    b = lanes(m, s, ks)
    if m.probe:
        probe(m, s, b[0])
    for k, y in zip(ks, b):
        a = m.xmm[d[1]][k]
        m.xmm[d[1]][k] = f(a, y)
        mark(m, a, y, m.xmm[d[1]][k])
    m.xorg[d[1]] = None


for _n in SCALAR:
    op(_n + "ss", _n + "ps")(_arith)


@op("comiss", "ucomiss")
def _comi(m, ins):
    d, s = ins.ops
    a, b = m.xmm[d[1]][0], lanes(m, s, (0,))[0]
    if m.probe:
        probe(m, s, b, a)
        probe(m, d, a, b)
    mark(m, a, b)
    _floating(m, ins)
    if m.probe:
        m.tag("un" if m.pf else "lt" if m.cf else "eq" if m.zf else "gt")


@op("cvtdq2ps")
def _cvtdq(m, ins):
    d, s = ins.ops
    m.xmm[d[1]][:] = [from_int(v) for v in lanes(m, s, range(4))]
    m.xorg[d[1]] = None


@op("cvtps2dq")
def _cvtps(m, ins):
    d, s = ins.ops
    values = lanes(m, s, range(4))
    mark(m, *values)
    _floating(m, ins)


@op("cvtsi2ss")
def _cvtsi(m, ins):
    d, s = ins.ops
    m.xmm[d[1]][0], m.xorg[d[1]] = from_int(m.get(s)), None


@op("cvttss2si", "cvtss2si")
def _cvtss(m, ins):
    d, s = ins.ops
    b = lanes(m, s, (0,))[0]
    if m.probe:
        probe(m, s, b)
    mark(m, b)
    _floating(m, ins)
    if m.get(d) == 0x80000000:
        m.q.add("convert-range")


@op("cmpss", "cmpps")
def _single(m, ins):
    d, s = ins.ops[:2]
    ks = (0,) if ins.mn.endswith("ss") else (0, 1, 2, 3)
    b = lanes(m, s, ks)
    if m.probe:
        probe(m, s, b[0], m.xmm[d[1]][0])
    for k, y in zip(ks, b):
        mark(m, m.xmm[d[1]][k], y)
    _floating(m, ins)


@op("movmskps")
def _movmsk(m, ins):
    x = m.xmm[ins.ops[1][1]]
    m.put(ins.ops[0], sum((x[k] >> 31) << k for k in range(4)))


assert AF | CF | OF | PF | SF | ZF == STATUS


@op("ldmxcsr", "stmxcsr", "xgetbv")
def _control(m, ins):
    if ins.mn == "xgetbv":
        if m.r[1]:
            raise Fault("unsupported XCR index")
        m.r[0], m.r[2], m.org[0], m.org[2] = 3, 0, None, None
    elif ins.mn == "stmxcsr":
        m.put(ins.ops[0], m.mxcsr)
    else:
        v = m.get(ins.ops[0])
        if v >> 16:
            raise Fault("reserved MXCSR bits")
        m.mxcsr = v


@op("unpcklpd", "unpckhpd", "shufpd")
def _shuffle(m, ins):
    d, s = ins.ops[:2]
    if s[0] == "m" and m.ea(s) & 15:
        raise Fault("unaligned SSE2 operand", m.ea(s))
    i = ins.ops[2][1] if len(ins.ops) == 3 else 3 if ins.mn == "unpckhpd" else 0
    a, b = m.xmm[d[1]], lanes(m, s, range(4))
    l, r = 2*(i & 1), i & 2
    m.xmm[d[1]], m.xorg[d[1]] = a[l:l+2] + b[r:r+2], None


def _input(u, fmt, mx):
    raw, den = x87.from_ieee(u, fmt)
    return ((raw[0] & 0x8000, 0), False) if den and mx & 64 else (raw, den)


def _single_input(mn):
    return "ss2" in mn or "ps2" in mn or (not mn.startswith("cvt") and mn.endswith(("ss", "ps")))


def _lane(mn, a, b, mx, pred):
    rc = mx >> 13 & 3
    if mn in ("cvtdq2pd", "cvtsi2sd"):
        return x87.to_ieee(x87.from_int(b - (1 << 32) if b >> 31 else b), x87.F64, rc)[:2]
    fmt = x87.F32 if _single_input(mn) else x87.F64
    y, den = _input(b, fmt, mx)
    if mn.startswith("cvt") and mn.endswith(("2si", "2dq")):
        return x87.to_int(y, 32, 3 if mn.startswith("cvtt") else rc)[:2]
    if mn.startswith("cvt"):
        fmt = x87.F64 if mn.endswith("2sd") or mn.endswith("2pd") else x87.F32
        v, flags, _ = x87.to_ieee(y, fmt, rc)
    else:
        x, da = _input(0 if mn.startswith("sqrt") else a, fmt, mx)
        den = (den or da) and not x87.isnan(x87.cls(x)[0])
        if mn.startswith(("cmp", "comi", "ucomi", "min", "max")):
            o, snan, _ = x87.compare(x, y)
            flags = 2 if den and o is not None else 0
            if mn.startswith(("min", "max")):
                if o is None:
                    sign = 31 if fmt == x87.F32 else 63
                    return (b & (1 << sign) if not y[1] else b), 1
                return x87.to_ieee(x if o == (-1 if mn.startswith("min") else 1) else y, fmt, rc)[0], flags
            if o is None and (snan or mn.startswith("comi") or mn.startswith("cmp") and pred & 3 in (1, 2)):
                flags |= 1
            if not mn.startswith("cmp"):
                return {None: 69, -1: 1, 0: 64, 1: 0}[o], flags
            test = (o == 0, o == -1, o in (-1, 0), o is None)[pred & 3]
            return (1 << 64)-1 if test != bool(pred & 4) else 0, flags
        v, flags = _calc(mn[:-2], x, y, fmt, rc)
    if den and not flags & 5 and not x87.isnan(x87.cls(y)[0]):
        flags |= 2
    if mx & 0x8000 and x87.from_ieee(v, fmt)[1]:
        v, flags = v & (1 << (31 if fmt == x87.F32 else 63)), flags | 48
    return v, flags


@op("haddps")
def _horizontal(m, ins):
    d, s = ins.ops
    if s[0] == "m" and m.ea(s) & 15:
        raise Fault("unaligned HADDPS operand", m.ea(s))
    values = m.xmm[d[1]] + lanes(m, s, range(4))
    out, flags = [], 0
    for a, b in zip(values[::2], values[1::2]):
        value, raised = _lane("addps", a, b, m.mxcsr, 0)
        flags |= raised
        out.append(value)
    m.mxcsr |= flags
    if flags & ~(m.mxcsr >> 7):
        raise Fault("unmasked SIMD exception")
    m.xmm[d[1]], m.xorg[d[1]] = out, None


@op(*(k+s for k in (*SCALAR, "cmp") for s in ("sd", "pd")), "comisd", "ucomisd", "cvtsi2sd", "cvttsd2si",
    "cvtsd2si", "cvtsd2ss", "cvtss2sd", "cvtps2pd", "cvtpd2ps", "cvtdq2pd", "cvtpd2dq", "cvttpd2dq", "cvttps2dq")
def _floating(m, ins):
    d, s = ins.ops[:2]
    mn = ins.mn
    if s[0] == "m" and s[5] == 128 and m.ea(s) & 15:
        raise Fault("unaligned SSE2 operand", m.ea(s))
    n = 4 if mn in ("minps", "maxps", "cmpps", "cvtps2dq", "cvttps2dq") else 2 if "pd" in mn else 1
    step = 1 if _single_input(mn) or mn in ("cvtdq2pd", "cvtsi2sd") else 2
    src = [m.get(s)] if s[0] == "r" else lanes(m, s, range(n*step))
    a = m.xmm[d[1]] if d[0] == "x" else [0]*4
    out, raised = [], 0
    for i in range(n):
        b = sum(v << (32*k) for k,v in enumerate(src[i*step:(i+1)*step]))
        x = sum(v << (32*k) for k,v in enumerate(a[step*i:step*i+step]))
        v, flags = _lane(mn, x, b, m.mxcsr, ins.ops[2][1] if len(ins.ops) == 3 else 0)
        raised |= flags
        out.append(v & M32)
        if mn.endswith(("sd", "pd")):
            out.append(v >> 32)
    if raised & 1 and not m.mxcsr & 128:
        raised &= ~32
    m.mxcsr |= raised
    if raised & ~(m.mxcsr >> 7):
        raise Fault("unmasked SIMD exception")
    if mn.startswith(("comi", "ucomi")):
        m.zf, m.pf, m.cf = v >> 6, v >> 2 & 1, v & 1
        m.sf = m.af = m.of = 0
        m.undef &= ~STATUS
    elif d[0] == "r":
        m.put(d, v)
    else:
        m.xorg[d[1]] = None
        a[:] = out + ([0]*(4-len(out)) if n > 1 else a[len(out):])
