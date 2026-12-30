"""Boundary differential against the x86 MSVC probe and the rational checker.
Nearest existing: test_raw_x86_oracle_and_x87.py checks individual instruction scripts.
"""
import os
from pathlib import Path
import struct
import sys

import pytest

CORE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CORE), str(CORE / "tools"), str(CORE / "translator")]
from xbref import x87, x87_check as check

B = 1 << 63
OPS = dict(add=0xd8c1, sub=0xd8e1, mul=0xd8c9, div=0xd8f1, sqrt=0xd9fa, scale=0xd9fd,
           subr=0xd8e9, divr=0xd8f9)


def boundaries(p):
    unit = 1 << (64 - p)
    for sign in (0, 0x8000):
        for sig in sorted({1, 2, unit, unit + 1, 3 * unit, B // 2, B - unit, B - 1,
                           B, B + 1, B + unit, 2 * B - 1, max(1, unit // 2), B - unit // 2}):
            a = (sign | int(sig >= B), sig)
            for name in ("add", "sub"):
                for other in (sign, sign ^ 0x8000):
                    yield name, a, (other | 1, B)
                    yield name, a, (other, 1)
            for b in ((1, B), (x87.BIAS - 1, B), (x87.BIAS, B + 1)):
                yield "mul", a, b
            for b in (x87.from_int(2), x87.from_int(3), (x87.BIAS, B + 1)):
                yield "div", a, b
            yield "sqrt", a, x87.ZERO
            for n in (-1, -64, 1):
                yield "scale", a, x87.from_int(n)


def reference(name, a, b, p, rc):
    if name == "scale":
        raw, _, fl, cc = x87.d9(0xfd, a, b, rc, 0)
        # FSCALE always uses the full significand, even with PC=24/53.
        q = check.val(a) * check.TWO ** int(check.val(b))
        r, flags, up = check.oround(q, 64, rc)
        assert raw == check.encode(check.sign(a), r)
        assert fl == flags | (x87.DE if check.denormal(a) else 0)
        assert cc == (x87.C1 if up else 0)
        return (*raw, fl | cc)
    if name == "sqrt":
        assert check.check_sqrt(a, p, rc)
        raw, fl, up = x87.sqrt(a, p, rc)
    else:
        assert check.check_binop(name, a, b, p, rc)
        raw, fl, up = x87.binop(name, a, b, p, rc)
    return (*raw, fl | (x87.C1 if up else 0))


def hardware(probe, cw, name, a, b, sw=0):
    buf = bytearray(120)
    struct.pack_into("<H2xH2xH", buf, 0, cw, sw, 0xfff0)
    struct.pack_into("<QHQH", buf, 28, *a[::-1], *b[::-1])
    struct.pack_into("<H", buf, 118, OPS[name])
    probe.stdin.write(buf)
    probe.stdin.flush()
    out = probe.stdout.read(120)
    sig, se = struct.unpack_from("<QH", out, 28)
    return se, sig, struct.unpack_from("<H", out, 4)[0]


@pytest.mark.parametrize("p", [24, 53, 64])
@pytest.mark.parametrize("rc", range(4))
def test_tiny_product(p, rc):
    for s in (0, 1):
        up = rc == (1 if s else 2)
        assert reference("mul", (1 | s << 15, B), (1, B), p, rc) == (
            s << 15, (1 << (64 - p)) if up else 0, x87.UE | x87.PE | (x87.C1 if up else 0))


@pytest.mark.skipif(os.getenv("VSCMD_ARG_TGT_ARCH") != "x86", reason="requires x86 MSVC")
def test_hardware_boundaries():
    import check_decoder
    with check_decoder.hardware() as probe:
        for pc, p in x87.PREC.items():
            for rc in range(4):
                cw = 0x7f | pc << 8 | rc << 10
                for name, a, b in boundaries(p):
                    assert hardware(probe, cw, name, a, b) == reference(name, a, b, p, rc), (cw, name, a, b)

        # Use the same sticky ZE and condition code as the compiled inline
        # probe. Dead-status variants are checked after their next writers.
        from test_inline_x87 import wide
        names = ("add", "sub", "mul", "div", "subr", "divr", "sqrt")
        for (cw, op, ase, av, bse, bv), row in wide():
            if op < len(names):
                got = hardware(probe, cw, names[op], (ase, av), (bse, bv), x87.ZE | x87.C2)
                assert got == row[:3], (cw, op, ase, av, bse, bv)
