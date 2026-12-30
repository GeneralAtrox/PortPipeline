"""xbref: bit scans and tests, double shifts, rotates through carry, cmpxchg and xadd, bswap, xlatb, loop, enter, pushfd,
popfd and salc. Written from the Intel reference, one step at a time where the lifter's C works in one expression
(rcl, rcr), so the two can disagree."""
from .machine import AF, Fault, CF, M32, OF, PF, SF, STATUS, ZF, op
from .ops_int import nb, sgn, szp
from .ops_more import _compare


@op("ud2")
def _invalid(m, ins):
    raise Fault("invalid opcode at %08x" % ins.addr)


@op("tzcnt", "lzcnt")
def _tzcnt(m, ins):
    d, s = ins.ops
    value = m.get(s)
    count = (value & -value).bit_length() - 1 if value else nb(d)
    if ins.mn == "lzcnt":
        count = nb(d) - value.bit_length()
    m.put(d, count)
    m.cf, m.zf = int(not value), int(not count)
    m.undef = (m.undef & ~(ZF | CF)) | OF | SF | AF | PF


@op("bsf", "bsr")
def _scan(m, ins):
    d, s = ins.ops
    v = m.get(s)
    m.zf = 1 if v == 0 else 0
    if v:
        m.put(d, (v & -v).bit_length() - 1 if ins.mn == "bsf" else v.bit_length() - 1)
    m.undef = (m.undef & ~ZF) | CF | OF | SF | AF | PF


def _bit(mn, v, k):
    return {"bts": v | 1 << k, "btr": v & ~(1 << k), "btc": v ^ 1 << k}[mn]


@op("bt", "bts", "btr", "btc")
def _bt(m, ins):
    d, s = ins.ops
    bits, off = nb(d), m.get(s)
    if d[0] == "m" and s[0] == "r":
        word, k = divmod(sgn(off, bits), bits)
        size = bits // 8
        a = (m.ea(d) + word * size) & M32
        v = m.load(a, size)
        m.cf = v >> k & 1
        if ins.mn != "bt":
            m.store(a, size, _bit(ins.mn, v, k))
    else:
        k = off & (bits - 1)
        v = m.get(d)
        m.cf = v >> k & 1
        if ins.mn != "bt":
            m.put(d, _bit(ins.mn, v, k) & ((1 << bits) - 1))
    m.undef = (m.undef & ~CF) | OF | SF | AF | PF


def _unchanged(m, d, a):
    if d[0] == "m":
        m.put(d, a, m.org32(d))


@op("shld", "shrd")
def _dshift(m, ins):
    d, s, c = ins.ops
    n, a = m.get(c) & 31, m.get(d)
    if n == 0:
        return _unchanged(m, d, a)
    b = m.get(s)
    bits = nb(d)
    if bits == 16 and ins.mn == "shld":
        r = a
        for _ in range(n):
            m.cf = r >> 15
            r, b = ((r << 1) & 65535) | (b >> 15), ((b << 1) & 65535) | m.cf
    elif bits == 16:
        r = a
        for _ in range(n):
            m.cf = r & 1
            r, b = (r >> 1) | ((b & 1) << 15), (b >> 1) | (m.cf << 15)
    elif ins.mn == "shld":
        r, m.cf = ((a << n) | (b >> (32 - n))) & M32, a >> (32 - n) & 1
    else:
        r, m.cf = ((a >> n) | (b << (32 - n))) & M32, a >> (n - 1) & 1
    szp(m, r, bits)
    m.undef = (m.undef & ~(CF | ZF | SF | PF)) | AF
    if n == 1:
        m.of = (r ^ a) >> (bits - 1) & 1
        m.undef &= ~OF
    else:
        m.undef |= OF
    if n > bits:
        m.undef |= STATUS
    m.put(d, r)


@op("rcl", "rcr")
def _rc(m, ins):
    d, c = ins.ops
    bits = nb(d)
    n, a = m.get(c) & 31, m.get(d)
    if n % (bits + 1) == 0:
        return _unchanged(m, d, a)
    m.need(CF)
    v, top = m.cf << bits | a, bits - 1
    for _ in range(n % (bits + 1)):
        v = ((v << 1) | (v >> bits)) & ((2 << bits) - 1) if ins.mn == "rcl" else (v >> 1) | ((v & 1) << bits)
    r, m.cf = v & ((1 << bits) - 1), v >> bits
    if n == 1:
        m.of = (r >> top) ^ m.cf if ins.mn == "rcl" else (r >> top) ^ (r >> (top - 1) & 1)
        m.undef &= ~OF
    else:
        m.undef |= OF
    m.undef &= ~CF
    m.put(d, r)


@op("cmpxchg8b")
def _cmpxchg8b(m, ins):
    addr = m.ea(ins.ops[0])
    old = m.load(addr, 8)
    equal = m.r[0] == old & M32 and m.r[2] == old >> 32
    m.store(addr, 8, m.r[3] | m.r[1] << 32 if equal else old)
    if not equal:
        m.put(("r", 0, 32), old)
        m.put(("r", 2, 32), old >> 32)
    m.zf = int(equal)
    m.undef &= ~ZF


@op("cmpxchg")
def _cmpxchg(m, ins):
    d, s = ins.ops
    acc = ("r", 0, nb(d))
    a, b = m.get(acc), m.get(d)
    _compare(m, a, b, nb(d))
    if m.zf:
        m.put(d, m.get(s))
    else:
        _unchanged(m, d, b)
        m.put(acc, b)


@op("xadd")
def _xadd(m, ins):
    d, s = ins.ops
    bits = nb(d)
    a, b = m.get(d), m.get(s)
    t, st = a + b, sgn(a, bits) + sgn(b, bits)
    r = t & ((1 << bits) - 1)
    m.cf = 1 if t >> bits else 0
    m.of = 0 if -(1 << (bits - 1)) <= st < (1 << (bits - 1)) else 1
    m.af = 1 if (a & 15) + (b & 15) > 15 else 0
    szp(m, r, bits)
    m.undef &= ~STATUS
    # A memory address can itself use the exchanged source register.
    if d[0] == "m":
        m.put(d, r)
        m.put(s, a)
    else:
        m.put(s, a)
        m.put(d, r)


@op("xlatb")
def _xlatb(m, ins):
    m.put(("r", 0, 8), m.load((m.r[3] + (m.r[0] & 0xFF)) & M32, 1))


@op("bswap", "movbe")
def _bswap(m, ins):
    d, s = ins.ops[0], ins.ops[-1]
    v = int.from_bytes(m.get(s).to_bytes(nb(s)//8, "little"), "big")
    m.put(d, 0 if ins.mn == "bswap" and nb(d) == 16 else v)


@op("popcnt", "crc32")
def _count(m, ins):
    d, s = ins.ops
    v = m.get(s)
    if ins.mn == "popcnt":
        m.zf = int(not v)
        m.cf = m.pf = m.af = m.sf = m.of = m.undef = 0
        m.put(d, v.bit_count())
    else:
        crc = m.get(d)
        for byte in v.to_bytes(nb(s)//8, "little"):
            crc ^= byte
            for _ in range(8):
                crc = (crc >> 1) ^ (0x82f63b78 if crc & 1 else 0)
        m.put(d, crc)


@op("loop", "loope", "loopne")
def _loop(m, ins):
    count = ("r", 1, 16 if ins.addr16 else 32)
    m.put(count, (m.get(count) - 1) % (1 << nb(count)))
    t = m.get(count) != 0
    if ins.mn != "loop":
        m.need(ZF)
        t = t and m.zf == (1 if ins.mn == "loope" else 0)
    if m.probe:
        m.tag("T" if t else "N")
    if not t:
        return None
    tgt = ins.ops[0][1]
    return tgt if tgt in m.fn.insns else m.mock(tgt, m.fn.purge, tgt)


def _push(m, v, n=4):
    m.r[4] = (m.r[4] - n) & M32
    m.store(m.r[4], n, v % (1 << (8*n)))


@op("enter")
def _enter(m, ins):
    n, level = ins.ops[0][2]//8, ins.ops[1][1]
    _push(m, m.r[5], n)
    frame = m.r[4]
    for j in range(1, level):
        _push(m, m.load((m.r[5] - j*n) & M32, n), n)
    if level:
        _push(m, frame, n)
    m.put(("r", 5, 8*n), frame % (1 << (8*n)))
    m.r[4] = (m.r[4] - ins.ops[0][1]) & M32


@op("pushad")
def _pushad(m, ins):
    for value, origin in zip(m.r.copy(), m.org.copy()):
        _push(m, value)
        if origin:
            m.shadow[m.r[4]] = origin


@op("popad")
def _popad(m, ins):
    for i in reversed(range(8)):
        if i != 4:
            slot = ("m", 4, None, 1, 0, 32)
            m.put(("r", i, 32), m.get(slot), m.org32(slot))
        m.r[4] = (m.r[4] + 4) & M32


@op("pushfd")
def _pushfd(m, ins):
    m.need(STATUS)
    _push(m, m.flags_word() | 0x202, 2 if ins.ops else 4)


@op("popfd")
def _popfd(m, ins):
    n = 2 if ins.ops else 4
    v = m.load(m.r[4], n)
    m.r[4] = (m.r[4] + n) & M32
    m.cf, m.pf, m.af, m.zf, m.sf = v & 1, v >> 2 & 1, v >> 4 & 1, v >> 6 & 1, v >> 7 & 1
    m.df, m.of = v >> 10 & 1, v >> 11 & 1
    m.undef &= ~STATUS


@op("salc")
def _salc(m, ins):
    m.need(CF)
    m.put(("r", 0, 8), 0xFF if m.cf else 0)
