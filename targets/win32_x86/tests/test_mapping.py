"""In-memory PE32 fixture for strict pre-translation rebasing."""
from pathlib import Path
import struct
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from catalog_inputs import build
from winx86 import pe

PREF, BASE, OPT = 0x20000000, 0x12000000, 0x98


def module():
    b = bytearray(0x600)
    b[:2] = b"MZ"
    struct.pack_into("<I", b, 0x3c, 0x80)
    struct.pack_into("<4sHHIIIHH", b, 0x80, b"PE\0\0", 0x14c, 2, 0, 0, 0, 224, 0x2000)
    struct.pack_into("<H", b, OPT, 0x10b)
    for off, value in [(16, 0x1000), (28, PREF), (32, 4096), (56, 0x3000), (60, 512), (92, 16)]:
        struct.pack_into("<I", b, OPT+off, value)
    for k, rva, size in [(0, 0x2020, 0x50), (1, 0x2080, 40), (5, 0x2000, 12)]:
        struct.pack_into("<II", b, OPT+96+8*k, rva, size)
    for k, name, flags in [(0, b".text", 0x60000020), (1, b".rdata", 0x40000040)]:
        s = OPT+224+40*k
        struct.pack_into("<8sIIII", b, s, name, 0x300, (k+1)*4096, 512, (k+1)*512)
        struct.pack_into("<I", b, s+36, flags)
    b[512:518] = b"\xb8" + struct.pack("<I", PREF+0x1020) + b"\xc3"
    struct.pack_into("<IIHH", b, 1024, 0x1000, 12, 0x3001, 0)
    struct.pack_into("<6I", b, 0x430, 17, 1, 1, 0x2050, 0x2054, 0x2058)
    struct.pack_into("<IIH", b, 0x450, 0x1000, 0x2060, 0)
    b[0x460:0x464] = b"Run\0"
    struct.pack_into("<5I", b, 0x480, 0x20c0, 0, 0, 0x20b0, 0x20d0)
    b[0x4b0:0x4b6] = b"x.dll\0"
    struct.pack_into("<I", b, 0x4c0, 0x80000009)
    return b


@pytest.mark.parametrize("base", [PREF, BASE, 0xe0000000])
def test_load_is_deterministic_and_preserves_header_and_rvas(base):
    raw = module()
    x, img = pe.load(raw, base)
    assert pe.load(raw, base) == (x, img)
    assert img[:512] == raw[:512] and x["preferred_base"] == PREF
    assert x["entry"] == base+0x1000 and x["sections"][1]["va"] == base+0x2000
    assert pe.relocations(img, x) == [base+0x1001]
    assert struct.unpack_from("<I", img, 0x1001)[0] == base+0x1020
    assert img[0x1200:0x1300] == bytes(256)
    assert pe.exports(img, x) == {base+0x1000: "Run"}
    assert pe.export_rows(img, x)[0]["ordinal"] == 17
    assert pe.imports(img, x)[0]["slot"] == base+0x20d0


@pytest.mark.parametrize("offset,fmt,value", [
    (0x408, "H", 0xa001), (0x408, "H", 0x32ff), (0x40a, "H", 0x3001), (0x40a, "H", 0x3003),
    (0x400, "I", 0), (0x400, "I", 0x2000), (0x400, "I", 0x4000),
    (0x404, "I", 7), (0x404, "I", 13), (0x404, "I", 11), (0x404, "I", 8),
    (OPT+96+40, "I", 0x2ffa), (OPT+96+44, "I", 11), (0x96, "H", 0x2001),
    (OPT+96+72, "I", 0x2030), (OPT+96+104, "I", 0x2030), (0x450, "I", 0x2060),
])
def test_invalid_directory_or_unsupported_module(offset, fmt, value):
    raw = module()
    struct.pack_into("<"+fmt, raw, offset, value)
    with pytest.raises(pe.PeError):
        pe.load(raw, BASE)


def extended(rva=True):
    raw = module()
    struct.pack_into("<I", raw, OPT+224+40+36, 0xc0000040)
    struct.pack_into("<II", raw, OPT+96+72, 0x2100, 24)
    struct.pack_into("<6I", raw, 0x500, PREF+0x2120, PREF+0x2124, PREF+0x2124, PREF+0x2128, 4, 0)
    struct.pack_into("<II", raw, 0x528, PREF+0x1000, 0)
    struct.pack_into("<II", raw, OPT+96+104, 0x2140, 64)
    va = 0 if rva else PREF
    struct.pack_into("<8I", raw, 0x540, int(rva), va+0x20b0, va+0x2180, va+0x2184, va+0x2190, 0, 0, 0)
    struct.pack_into("<III", raw, 0x590, va+0x21a0, 0x8000000a, 0)
    raw[0x5a2:0x5a7] = b"Read\0"
    # HIGHLOW entries for the TLS VAs, including the callback array.
    sites = [0x3100, 0x3104, 0x3108, 0x310c, 0x3128, 0]
    if not rva:
        sites.extend([0x3144, 0x3148, 0x314c, 0x3150, 0x3190, 0])
    size = 8+2*len(sites)
    struct.pack_into("<I", raw, OPT+96+44, 12+size)
    struct.pack_into("<II%dH" % len(sites), raw, 0x40c, 0x2000, size, *sites)
    return raw


@pytest.mark.parametrize("base", [PREF, BASE])
@pytest.mark.parametrize("rva", [True, False])
def test_strict_tls_delay_and_mapped_data(base, rva):
    raw = extended(rva)
    struct.pack_into("<I", raw, 0x450, 0x2120)
    x, img = pe.load(raw, base)
    assert not pe.exports(img, x)
    assert pe.tls(img, x) == dict(start=base+0x2120, end=base+0x2124, index=base+0x2124,
                                   zero=4, callbacks=[base+0x1000])
    assert [(i["slot"], i["name"], i["ordinal"]) for i in pe.imports(img, x) if i["delay"]] == [
        (base+0x2184, "Read", None), (base+0x2188, None, 10)]


@pytest.mark.parametrize("off,value", [
    (0x504, PREF+0x2110), (0x508, PREF+0x1000), (0x50c, PREF+0x21fe), (0x528, PREF+0x2100),
    (0x540, 2), (0x544, 0x5000), (0x54c, 0x22fc), (0x550, 0x21ff), (0x590, 0x21fe),
    (0x560, 1), (OPT+96+108, 32), (0x450, 0x3000),
])
def test_strict_invalid_extended_directories(off, value):
    raw = extended()
    struct.pack_into("<I", raw, off, value)
    with pytest.raises(pe.PeError):
        pe.load(raw, PREF)


def test_one_pass_workspace(tmp_path):
    src = tmp_path / "fixture.bin"
    src.write_bytes(module())
    info, stats = build(src, None, tmp_path / "ws", "fixture", load_base=BASE)
    assert stats["functions"] == 1 and info["entry"] == BASE+4096
    assert info["preferred_base"] == PREF and info["relocation_rvas"] == [4097]
    img = (tmp_path / "ws/image.bin").read_bytes()
    assert struct.unpack_from("<I", img, 4097)[0] == BASE+0x1020
    assert struct.unpack_from("<I", img, 0x20d0)[0] == 0x80000000
    assert src.read_bytes() == module()
