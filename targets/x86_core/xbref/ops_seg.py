"""Independent user-mode selector model for xbref."""
from .machine import Fault, M32, ZF, op


def check(m, i):
    if i.rep and i.mn in ("movs", "cmps", "lods", "stos", "scas") and not (m.r[1] & (65535 if i.addr16 else M32)):
        return
    for k, sel in enumerate(m.seg):
        if i.access & (1 << k) and (sel < 4 or (sel >> 3 == 7) != (k == 4)):
            raise Fault("invalid segment access")


def readable(sel):
    return not sel & 4 and sel >> 3 in (3, 4, 7)


def assign(m, k, sel):
    if k == 1 or (k == 2 and sel != 35) or (sel >= 4 and not readable(sel)):
        raise Fault("invalid segment selector")
    m.seg[k] = sel


@op("pushseg", "popseg")
def stack(m, i):
    _, k, size = i.ops[0]
    sp = m.r[4]
    if i.mn == "pushseg":
        sp = (sp - size // 8) & M32
        m.store(sp, 2, m.seg[k])
    else:
        assign(m, k, m.load(sp, 2))
        sp = (sp + size // 8) & M32
    m.r[4], m.org[4] = sp, None


@op("getseg", "setseg", "les", "verr")
def transfer(m, i):
    dst, *src = i.ops
    if i.mn == "verr":
        m.zf = int(readable(m.get(dst)))
        m.undef &= ~ZF
    elif i.mn == "getseg":
        m.put(dst, m.seg[src[0][1]])
    elif i.mn == "setseg":
        assign(m, dst[1], m.get(src[0]))
    else:
        address = m.ea(src[0])
        offset = m.load(address, 4)
        assign(m, 0, m.load((address + 4) & M32, 2))
        m.put(dst, offset)
