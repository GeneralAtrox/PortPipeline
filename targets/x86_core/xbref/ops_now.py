"""AMD 3DNow! reference using exact finite arithmetic and x87 physical registers."""
from . import fpx, ops_sse as fp
from .machine import op
from .ops_mmx import join, mm, set_mm, signed, source, split


def flush(u):
    return u if u & 0x7f800000 else u & 0x80000000


def estimate(b, root):
    sign, mag = b & 0x80000000, b & 0x7fffffff
    if not mag:
        return sign | 0x7f7fffff
    v = fp.arith("div", 0x3f800000, fp.sqrt(mag) if root else mag)
    if v < 0x7f000000:
        v = (v + 256) & ~511
    return sign | flush(v)


def correction(a, b, root):
    if all(u & 0x7f800000 != 0x7f800000 for u in (a, b)):
        product = fp.value(a) * fp.value(b)
        q = (3 - product) / 2 if root else 2 - product
        return fpx.pack(int(q < 0), abs(q))
    product = fp.arith("mul", a, b)
    diff = fp.arith("sub", 0x40400000 if root else 0x40000000, product)
    return fp.arith("mul", diff, 0x3f000000) if root else diff


def lane(name, a, b):
    if name == "pf2id":
        return 0x7fffffff if 0x4f000000 <= b <= fp.INF else fp.to_int(b, True)
    if name.startswith("pfcmp"):
        return -int(fp.order(a, b) in {"pfcmpgt": (1,), "pfcmpge": (0, 1), "pfcmpeq": (0,)}[name])
    if name in ("pfmin", "pfmax"):
        return fp.minmax(name[2:], a, b)
    if name in ("pfrcpit1", "pfrsqit1"):
        return flush(correction(a, b, name == "pfrsqit1"))
    if name == "pfsubr":
        a, b, name = b, a, "pfsub"
    return flush(fp.arith("mul" if name == "pfrcpit2" else name[2:], a, b))


def int_float(bits):
    number = signed(bits, 32)
    rounded = fp.from_int(bits)
    return rounded - int(abs(fp.value(rounded)) > abs(number))


@op("pfadd", "pfmul", "pfrcp", "pfrcpit1", "pfrcpit2", "femms", "pfsub", "pfsubr", "pfacc",
    "pfnacc", "pfpnacc", "pfcmpgt", "pfcmpge", "pfcmpeq", "pfrsqrt", "pfrsqit1", "pswapd",
    "pi2fd", "pf2id", "pfmin", "pfmax")
def _now(m, ins):
    name = ins.mn
    if name == "femms":
        m.ftop, m.fempty = 0, 255
        return
    d, s = ins.ops
    x, y = split(mm(m, d), 32), split(source(m, s), 32)
    if name == "pswapd":
        result = y[::-1]
    elif name == "pi2fd":
        result = list(map(int_float, y))
    elif name in ("pfrcp", "pfrsqrt"):
        result = [estimate(flush(y[0]), name == "pfrsqrt")] * 2
    elif name.endswith("acc"):
        result = [lane("pfadd" if name == "pfacc" else "pfsub", *map(flush, x)),
                  lane("pfsub" if name == "pfnacc" else "pfadd", *map(flush, y))]
    else:
        result = [lane(name, flush(a), flush(b)) for a, b in zip(x, y)]
    set_mm(m, d, join(result, 32))
