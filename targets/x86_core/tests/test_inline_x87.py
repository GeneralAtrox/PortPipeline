"""Compiled fast paths against xbref. Nearest existing: test_x87_boundaries
tests tiny arithmetic against an independent hardware probe.
"""
import os
from pathlib import Path
import itertools
import random
import struct
import subprocess
import sys

import pytest

CORE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(CORE))
from xbref import x87

ROW = struct.Struct("<6Q")


def vectors():
    rng = random.Random(910)
    for pc, precision in x87.PREC.items():
        for rc in range(4):
            cw = 0x7f | pc << 8 | rc << 10
            for i in range(256):
                def value(exponent):
                    n = rng.choice([precision, precision, precision, 64])
                    sig = ((1 << (n-1)) | rng.getrandbits(n-1)) << (64-n)
                    return exponent + x87.BIAS | rng.randrange(2) << 15, sig

                a = value(rng.randint(-50, 50))
                b = value(rng.choice([rng.randint(-50, 50), a[0] % 32768 - x87.BIAS - rng.randrange(70)]))
                if i % 8 == 0:
                    b = a
                elif i % 8 == 1:
                    b = (a[0] ^ 0x8000, a[1])
                elif i % 8 == 2:
                    b = rng.choice([(0, 0), (0x8000, 0), (0, 1), (0x7fff, 1 << 63)])
                for op, kind in enumerate(("add", "sub", "mul", "div", "sub", "div", "sqrt", "compare",
                                           "float", "double", "i16", "i32", "i64", "load32", "load64")):
                    result, flags, up, word, cc = a, 0, False, 0, x87.C2
                    if op <= 5:
                        x, y = (b, a) if op >= 4 else (a, b)
                        result, flags, up = x87.binop(kind, x, y, precision, rc)
                    elif op == 6:
                        result, flags, up = x87.sqrt(a, precision, rc)
                    elif op == 7:
                        order, _, den = x87.compare(a, b)
                        flags = x87.DE if den else 0
                        cc = {-1: x87.C0, 0: x87.C3, 1: 0}[order]
                    elif op <= 9:
                        word, flags, up = x87.to_ieee(a, x87.F32 if op == 8 else x87.F64, rc)
                    elif op <= 12:
                        word, flags, up = x87.to_int(a, 16 << (op-10), rc)
                    else:
                        bits = a[1] & (0xffffffff if op == 13 else 0xffffffffffffffff)
                        result, den = x87.from_ieee(bits, x87.F32 if op == 13 else x87.F64)
                        if (result[0] & 0x7fff) == 0x7fff:
                            continue
                        flags = x87.DE if den else 0
                    sw = x87.ZE | flags | cc | (x87.C1 if up else 0)
                    yield (cw, op, *a, *b), (*result, sw, word, 6, 63)


def chopped():
    """Truncation to 53 bits: near and far exponents, cancellation, exact and
    inexact results, zeros, wide significands, and IEEE memory operands."""
    rng = random.Random(653)
    cw = 0xe7f

    def number(exponent, bits):
        sig = ((1 << (bits-1)) | rng.getrandbits(bits-1)) << (64-bits)
        return max(1, min(0x7ffe, exponent + x87.BIAS)) | rng.randrange(2) << 15, sig

    def width():
        return rng.choice([1, 12, 24, 24, 53, 53, 53, 53, 64])

    def pair(reach):
        a = number(rng.choice([rng.randint(-50, 50), rng.randint(-reach, reach), -reach, reach]), width())
        near = (a[0] & 0x7fff) - x87.BIAS
        b = number(rng.choice([rng.randint(-50, 50), rng.randint(-reach, reach), near-rng.randrange(70),
                               near-rng.randrange(3), near]), width())
        choice = rng.randrange(24)
        if choice < 2:
            b = a[0] ^ 0x8000 * choice, a[1]
        elif choice < 4:
            b = b[0], a[1] ^ 1 << rng.choice([11, 12, 40])
        elif choice < 6:
            b = rng.choice([0, 0x8000]), 0
        elif choice < 8:
            a = rng.choice([0, 0x8000]), 0
        return a, b

    def row(op, a, operand, result, flags, up=False, cc=x87.C2):
        sw = x87.ZE | flags | cc | (x87.C1 if up else 0)
        return (cw, op, *a, *operand), (*result, sw, sw | 6 << 11 if op >= 15 else 0, 6, 63)

    for i in range(6000):
        a, b = pair(rng.choice([120, 905, 1100, 16380]))
        for op, kind in enumerate(("add", "sub", "mul", "div", "sub", "div")):
            x, y = (b, a) if op >= 4 else (a, b)
            yield row(op, a, b, *x87.binop(kind, x, y, 53, 3))
            for base, fmt, size in ((20, x87.F32, 8), (26, x87.F64, 11)):
                wide = rng.choice([rng.randrange(1, (1 << size)-1), (1 << (size-1)) - 1 + rng.randint(-20, 20)])
                shift = 23 if size == 8 else 52
                bits = rng.randrange(2) << (shift+size) | wide << shift | rng.getrandbits(shift)
                bits = rng.choice([bits, bits, bits, bits & ~((1 << (shift-8)) - 1), bits >> (shift+size) << (shift+size)])
                m, den = x87.from_ieee(bits, fmt)
                assert not den
                x, y = (m, a) if op >= 4 else (a, m)
                yield row(base+op, a, (0, bits), *x87.binop(kind, x, y, 53, 3))
        yield row(15, a, b, a, 0)
        yield row(16, a, b, (a[0] ^ 0x8000, a[1]), 0)
        yield row(17, a, b, (a[0] & 0x7fff, a[1]), 0)
        value = rng.getrandbits(64) >> rng.randrange(64)
        value = value if value < 1 << 63 else value - (1 << 64)
        top = abs(value).bit_length()
        yield row(18, a, (0, value % (1 << 64)),
                  ((value < 0) << 15 | top + 0x3ffe, abs(value) << (64-top)) if value else (0, 0), 0)
        order, _, den = x87.compare(a, m)
        yield row(19, a, (0, bits), a, x87.DE if den else 0, cc={-1: x87.C0, 0: x87.C3, 1: 0}[order])


def wide():
    rng = random.Random(2727)
    for cw in (0x27f, 0x7f, 0xe7f, 0x37f):
        precision, rc = x87.PREC[(cw >> 8) & 3], cw >> 10
        limit = 100 if precision == 24 else 900
        special = [(0, 0), (32768, 0), (0, 1), (0x7fff, 0xc000000000000123)]
        for exponent in range(-limit, limit+1):
            def term(e):
                sig = (1 << 63) | rng.getrandbits(precision-1) << (64-precision)
                return (x87.BIAS + e) | (rng.randrange(2) << 15), sig
            a, b = term(exponent), term(rng.randint(-limit, limit))
            if exponent % 17 == 0:
                a = rng.choice(special)
            elif exponent % 13 == 0:
                b = rng.choice(special)
            for op, kind in enumerate(("add", "sub", "mul", "div", "sub", "div", "sqrt")):
                x, y = (b, a) if op >= 4 else (a, b)
                result, flags, up = (x87.sqrt(a, precision, rc) if op == 6 else
                                     x87.binop(kind, x, y, precision, rc))
                sw = x87.ZE | flags | x87.C2 | (x87.C1 if up else 0)
                yield (cw, op, *a, *b), (*result, sw, 0, 6, 63)
                yield (cw, op+32, *a, *b), (*result, x87.C2, 0, 6, 63)


def stores():
    """Float and integer stores at exact ties, one step either side, and the last values in range."""
    rng = random.Random(1001)
    for rc in range(4):
        cw = 0x27f | rc << 10
        for op, bits in ((8, 0), (10, 16), (11, 32), (12, 64)):
            for e in range(-3, 66):
                keep = 24 if op == 8 else min(max(e+1, 0), 64)
                for _ in range(24):
                    drop = 64-keep
                    whole = rng.choice([rng.getrandbits(keep), (1 << keep)-1, (1 << keep)-2, 1 << keep >> 1]) if keep else 0
                    half = 1 << drop >> 1
                    rest = rng.choice([0, 1, half, half-1, half+1, (1 << drop)-1]) if drop > 1 else rng.randrange(1 << drop)
                    a = (x87.BIAS + e) | rng.randrange(2) << 15, ((whole << drop) + max(rest, 0) | 1 << 63) % (1 << 64)
                    word, flags, up = x87.to_ieee(a, x87.F32, rc) if op == 8 else x87.to_int(a, bits, rc)
                    sw = x87.ZE | flags | x87.C2 | (x87.C1 if up else 0)
                    yield (cw, op, *a, 0, 0), (*a, sw, word, 6, 63)


def store_edges():
    """Both store forms, including sticky flags, C1 and the surviving stack slot."""
    top = 1 << 63
    sentinel = x87.from_int(-17)
    cases = [(0, 0), (0, 1), (0, top-1), (0x7fff, top), (0x7fff, top+19),
             (0x7fff, top+(top >> 1)+123), (0x7ffe, 2*top-1)]
    for e in (-150, -149, -127, -126, -1, 0, 1, 14, 15, 30, 31, 62, 63, 126, 127, 128):
        # Both tie parities, carry into the next exponent and signed overflow.
        sigs = {top, 2*top-1}
        for shift in {40, max(1, min(63, 63-e))}:
            half = 1 << (shift-1)
            for mid in (top+half, top+3*half, 2*top-half):
                sigs.update(s for s in range(mid-1, mid+2) if top <= s < 2*top)
        cases.extend((x87.BIAS+e, s) for s in sorted(sigs))
    for pc, rc in itertools.product(x87.PREC, range(4)):
        cw = 0x7f | pc << 8 | rc << 10
        for (e, sig), sign in itertools.product(cases, (0, 0x8000)):
            a = e | sign, sig
            for op in (8, 9, 10, 11, 12):
                if op <= 9:
                    word, flags, up = x87.to_ieee(a, x87.F32 if op == 8 else x87.F64, rc)
                else:
                    word, flags, up = x87.to_int(a, 16 << (op-10), rc)
                sw = x87.ZE | flags | x87.C2 | (x87.C1 if up else 0)
                yield (cw, op, *a, *sentinel), (*a, sw, word, 6, 63)
                yield (cw, op | 256, *a, *sentinel), (*sentinel, sw, word, 7, 127)
        for op, fmt, high, shift in ((13, x87.F32, 31, 23), (14, x87.F64, 63, 52)):
            inf = (1 << high) - (1 << shift)
            for raw in (0, 1, (1 << shift)-1, 1 << shift, inf-1, inf, inf+1, inf+(1 << (shift-1))):
                for sign in (0, 1 << high):
                    bits = raw | sign
                    value, flags = x87.load(bits, fmt)
                    yield (cw, op, 0, bits, *sentinel), (*value, x87.ZE | flags | x87.C2, 0, 6, 63)
        for n in (0, 1, -1, -32768, 32767, -2**31, 2**31-1, -2**63, 2**63-1):
            sw = x87.ZE | x87.C2
            for op in (18, 18 | 512):  # translated and checked decoder loads
                yield (cw, op, *sentinel, 0, n % 2**64), (*x87.from_int(n), sw, sw | 6 << 11, 6, 63)


@pytest.mark.skipif(os.getenv("VSCMD_ARG_TGT_ARCH") != "x64", reason="requires x64 MSVC")
def test_inline_x87(tmp_path):
    runtime = CORE / "runtime"
    sources = [runtime / f"xb_x87{suffix}.c" for suffix in ("_num", "_conv", "_chop")]
    exe = tmp_path / "inline_x87.exe"
    subprocess.run([os.getenv("XB_X87_CC", "cl"), "/nologo", "/std:c11", "/O2", "/W4", "/WX", "/fp:strict", "/DW32_PORT=1",
                    f"/I{runtime}", f"/I{CORE.parent / 'win32_x86/runtime'}", f"/Fe{exe}", CORE / "tests/inline_x87.c", *sources],
                   cwd=tmp_path, check=True)
    edges = list(store_edges())
    rows = list(itertools.chain(vectors(), chopped(), wide(), stores(), edges))
    raw = subprocess.check_output([exe], input=b"".join(ROW.pack(*v) for v, _ in rows), cwd=tmp_path)
    assert len(raw) == ROW.size * len(rows)
    for (inp, expected), got in zip(rows, ROW.iter_unpack(raw)):
        assert got == expected, (inp, expected, got)
    print(f"{len(rows)} vectors including {len(edges)} store/load edge cases")
