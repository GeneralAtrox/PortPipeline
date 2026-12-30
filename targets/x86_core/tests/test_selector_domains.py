"""Selector proofs must survive alternate predecessors and late case edges."""
from pathlib import Path
import struct
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "translator"))
from x86core import func
from x86core.workspace import Workspace

BASE, TABLE, MAP = 0x401000, 0x401200, 0x401100


def fixture(raw, count, reg=0, *, hole=None, boundary=None, case=128):
    buf = bytearray(512 + 4*count)
    code = bytes.fromhex(raw) + bytes((0xff, 0x24, 0x85 + 8*reg)) + struct.pack("<I", TABLE)
    buf[:len(code)] = code
    buf[len(code):256] = b"\xc3" * (256 - len(code))
    buf[256:260] = bytes((1, 2, 0, 1))
    for j in range(count):
        struct.pack_into("<I", buf, 512+4*j, 0 if j == hole else BASE + case)
    ws = Workspace.__new__(Workspace)
    ws.buf, ws.base, ws.wide = bytes(buf), BASE, True
    ws.functions, ws.starts = {BASE: {}}, [BASE]
    ws.sections = [dict(va=BASE, rawsize=boundary or len(buf), vsize=len(buf))]
    return ws


SIGNED = "6685ff 7c30 6683ff03 7f28 0fbfc7"
REMAP = "8d47fc 83f803 7720 8d4ffc 31d2 8a91 00114000"
RELOAD = "837c240403 7720 8b442404"


@pytest.mark.parametrize("raw,count,reg", [
    (SIGNED, 4, 0), ("6683f804 7720 25ffff0000", 5, 0),
    ("3c03 7720 0fb6c0", 4, 0), ("83f803 f3a4 5e 7720", 4, 0),
    ("6a03 40 59 39c8 7720", 4, 0), ("bf03000000 8bff 0fbfd3 39fa 7720", 4, 2),
    ("83f801 7220 83f804 7718 48", 4, 0), ("83ff01 7220 83ff04 7718 8d47ff", 4, 0),
    (REMAP, 3, 2), (RELOAD, 4, 0),
    ("85d2 740a c744240402000000 eb07 " + RELOAD, 4, 0),
    ("837e1803 7720 8b4618", 4, 0),
    ("31ed 0fbfcd 3c1e 7307", 1, 1),
    ("3c03 7720 0fbec0", 4, 0),
])
def test_proved(raw, count, reg):
    ws = fixture(raw, count, reg)
    result = func.translate(ws, BASE)
    assert result.c, result.blockers
    assert list(result.walk.table_sizes.values()) == [count]


@pytest.mark.parametrize("raw,count,reg", [
    ("6683ff03 7f28 0fbfc7", 4, 0), ("3c03 7720", 4, 0),
    ("83f804 7718 48", 4, 0), ("83ff04 7718 8d47ff", 4, 0),
    (REMAP.replace("31d2", "31c0"), 3, 2), (REMAP.replace("4ffc", "4ffb"), 3, 2),
    ("83f803 f3a6 5e 7720", 4, 0), ("83f803 f3a4 58 7720", 4, 0),
    ("837e1803 7720 e800000000 8b4618", 4, 0),
    ("837e1803 7720 890f 8b4618", 4, 0), ("837e1803 7720 46 8b4618", 4, 0),
    ("837e0003 7720 8946ff 8b06", 4, 0),
    ("85d2 740a c744240404000000 eb07 " + RELOAD, 4, 0),
    ("8b442404", 4, 0), ("8b4618", 5, 0),
    ("6a03 894424ff 59 39c8 7720", 4, 0),
])
def test_not_proved(raw, count, reg):
    assert not func.translate(fixture(raw, count, reg), BASE).c


def test_case_edge_skips_guard():
    ws = fixture(SIGNED, 4)
    buf = bytearray(ws.buf)
    buf[128:132] = bytes.fromhex("6647 eb87")  # inc di; jump to movsx
    ws.buf = bytes(buf)
    assert not func.translate(ws, BASE).c


def test_large_mapped_table():
    head = "8d47ff 3d6f050000 7720"
    assert func.translate(fixture(head, 1392), BASE).c
    for kw in ({"hole": 1391}, {"boundary": 512 + 4 * 1392 - 1}):
        assert not func.translate(fixture(head, 1392, **kw), BASE).c
    assert not func.translate(fixture("3d00100000 7720", 4097), BASE).c


@pytest.mark.parametrize("raw,reg", [(SIGNED, 7), ("83f801 7220 83f804 7718 48", 0),
                                      ("3c03 7720 0fb6c0", 0), (REMAP, 7)])
def test_raw_selector_targets(raw, reg):
    uc = pytest.importorskip("unicorn")
    from unicorn import x86_const as x
    ws = fixture(raw, 3 if raw == REMAP else 4, 2 if raw == REMAP else 0)
    result = func.translate(ws, BASE)
    site, = result.walk.table_sizes
    u = uc.Uc(uc.UC_ARCH_X86, uc.UC_MODE_32)
    u.mem_map(BASE, 4096)
    u.mem_write(BASE, ws.buf)
    for v in (0, 1, 2, 3, 4, 5, 6, 7, 0xff, 0xffff, 0x12340002, 0xffffffff):
        u.reg_write(x.UC_X86_REG_EDI if reg else x.UC_X86_REG_EAX, v)
        pc = BASE
        while BASE <= pc < site:
            u.emu_start(pc, site, count=1)
            pc = u.reg_read(x.UC_X86_REG_EIP)
        if u.reg_read(x.UC_X86_REG_EIP) == site:
            u.emu_start(site, BASE + 128, count=1)
            assert u.reg_read(x.UC_X86_REG_EIP) in result.walk.insns[site].table

def test_spill_before_compare():
    for middle in ("", "8d0c38 894c2420"):
        code = "89542418 " + middle + " 83fa03 7720 8b442418"
        assert func.translate(fixture(code, 4), BASE).c
    for middle in ("42", "890f", "89442417", "50", "e800000000"):
        code = "89542418 " + middle + " 83fa03 7720 8b442418"
        assert not func.translate(fixture(code, 4), BASE).c


def test_negated_fallthrough_and_taken_edges():
    ws = fixture("85c0 7406 83f904 7206 c3 83f904 7310 f7d9", 4, 1)
    # Two checks reach NEG by a taken JB and a fallthrough JAE.
    buf = bytearray(ws.buf)
    struct.pack_into("<I", buf, 20, TABLE + 12)
    ws.buf = bytes(buf)
    assert func.translate(ws, BASE).c
    buf[13] = 0x77
    ws.buf = bytes(buf)
    assert not func.translate(ws, BASE).c
