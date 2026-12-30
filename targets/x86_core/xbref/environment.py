"""Legacy x87 state images. Tags name physical registers, payload is in ST order."""
from . import fpu
from .machine import op


def tag(m, k):
    if m.fempty >> k & 1:
        return 3
    se, sig = m.fst[k]
    exponent = se & 32767
    if not (exponent or sig):
        return 1
    return 0 if 0 < exponent < 32767 and sig >> 63 else 2


@op("fnsave")
def save(m, i):
    address, stride = m.ea(i.ops[0]), i.ops[0][5] // 8
    tags = sum(tag(m, k) << (2*k) for k in range(8))
    for k, value in enumerate((m.fcw, m.fsw | m.ftop << 11, tags, 0, 0, 0, 0)):
        m.store(address + k*stride, stride, value)
    for k in range(8):
        se, sig = m.fst[(m.ftop+k) & 7]
        p = address + 7*stride + 10*k
        m.store(p, 8, sig)
        m.store(p+8, 2, se)
    fpu._fninit(m, i)


@op("frstor")
def restore(m, i):
    address, stride = m.ea(i.ops[0]), i.ops[0][5] // 8
    sw, tags = m.load(address+stride, 2), m.load(address+2*stride, 2)
    top = sw >> 11 & 7
    regs = [None]*8
    for k in range(8):
        p = address + 7*stride + 10*k
        regs[(top+k) & 7] = (m.load(p+8, 2), m.load(p, 8))
    fpu._fldcw(m, i)
    m.fst, m.ftop, m.fsw, m.fundef = regs, top, sw & ~0xb880, 0
    m.fempty = sum(1 << k for k in range(8) if tags >> (2*k) & 3 == 3)
