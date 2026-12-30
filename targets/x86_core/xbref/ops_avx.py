"""Reference AVX model. Treat each YMM as a little-endian byte string."""
import struct

from . import x87
from .machine import Fault, op


def read(m, o):
    if o[0] == "x":
        return struct.pack("<8I", *m.xmm[o[1]], *m.ymm_hi[o[1]])[:o[2]//8]
    return m.get(o).to_bytes(o[-1]//8, "little")


def write(m, d, data):
    if d[0] == "x":
        lanes = list(struct.unpack("<8I", data.ljust(32, b"\0")))
        m.xmm[d[1]], m.ymm_hi[d[1]], m.xorg[d[1]] = lanes[:4], lanes[4:], None
    else:
        m.put(d, int.from_bytes(data, "little"))


def convert(m, mn, b):
    flags, out = 0, []
    for k in range(2):
        if mn == "vcvtqq2pd":
            v, = struct.unpack_from("<q", b, 8*k)
            r, f, _ = x87.to_ieee(x87.from_int(v), x87.F64, (m.mxcsr >> 13) & 3)
        else:
            v, = struct.unpack_from("<I", b, 4*k)
            raw, den = x87.from_ieee(v, x87.F32)
            r, f, _ = x87.to_int(x87.ZERO if den and m.mxcsr & 64 else raw, 64, 3)
        out.append(r)
        flags |= f
    m.mxcsr |= flags
    if flags & ~(m.mxcsr >> 7):
        raise Fault("unmasked SIMD exception")
    return struct.pack("<QQ", *out)


@op("vzeroupper", "vmovd", "vmovdqu", "vmovntdq", "vpmovmskb", "vbroadcastss", "vinsertf128",
    "vpextrd", "vpinsrd", "vpshufb", "vpcmpeqb", "vpcmpeqw", "vpxor", "vxorps", "vcvtqq2pd", "vcvttps2qq")
def avx(m, ins):
    mn = ins.mn
    if mn == "vzeroupper":
        m.ymm_hi = [[0]*4 for _ in range(8)]
        return
    d, s, *rest = ins.ops
    a = read(m, s)
    if mn == "vmovntdq" and m.ea(d) % len(a):
        raise Fault("unaligned streaming store", m.ea(d))
    if mn in ("vmovdqu", "vmovntdq"):
        v = a
    elif mn == "vmovd":
        v = a[:4]
    elif mn == "vbroadcastss":
        v = a[:4] * (d[2]//32)
    elif mn == "vpmovmskb":
        v = sum((x >> 7) << i for i, x in enumerate(a)).to_bytes(4, "little")
    elif mn == "vpextrd":
        pos = 4*(rest[0][1] & 3)
        v = a[pos:pos+4]
    elif mn in ("vcvtqq2pd", "vcvttps2qq"):
        v = convert(m, mn, a)
    else:
        b = read(m, rest[0])
        if mn in ("vinsertf128", "vpinsrd"):
            pos = (rest[1][1] % (len(a)//len(b))) * len(b)
            v = a[:pos] + b + a[pos+len(b):]
        elif mn == "vpshufb":
            v = bytes(0 if x & 128 else a[i//16*16 + x % 16] for i, x in enumerate(b))
        elif mn in ("vpcmpeqb", "vpcmpeqw"):
            n = 1 if mn.endswith("b") else 2
            v = b"".join((b"\xff" if a[i:i+n] == b[i:i+n] else b"\0")*n for i in range(0, len(a), n))
        else:
            v = bytes(x ^ y for x, y in zip(a, b))
    write(m, d, v)
