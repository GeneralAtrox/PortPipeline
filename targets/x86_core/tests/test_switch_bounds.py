"""Translator range proofs with out-of-image sentinels on either side of each table.
Nearest existing: test_switch_vectors.py exercises the judge after translation.
"""
from pathlib import Path
import struct
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "translator"))
from x86core import func
from x86core.workspace import Workspace

BASE = 0x401000


def switch(prefix, first=0, end=4, sib=0x85, *, bad=None, back=None, offset=0x100, scaled=False):
    ws = Workspace.__new__(Workspace)
    buf = bytearray(b"\xcc" * 0x200)
    jump = bytes.fromhex("2e ffa0") if scaled else bytes([0xff, 0x24, sib])
    code = bytes.fromhex(prefix) + jump + struct.pack("<I", BASE + offset)
    for idx in range(first, end):
        target = 0x50 + (idx - first) * 8
        buf[target] = 0xc3
        if idx == first and back is not None:
            struct.pack_into("<Bi", buf, target, 0xe9, back - target - 5)
        if offset + 4 * idx >= 0:
            struct.pack_into("<I", buf, offset + 4 * idx, BASE + target if idx != bad else 0)
    buf[:len(code) + 1] = code + b"\xc3"
    ws.buf, ws.base, ws.wide = bytes(buf), BASE, True
    ws.functions, ws.starts = {BASE: {}}, [BASE]
    ws.sections = [dict(va=BASE, vsize=len(buf), rawsize=len(buf))]
    return func.translate(ws, BASE)


def test_rep_movs_preserves_eax_only_among_implicit_string_registers():
    assert switch("83e003 f3a5").c
    assert switch("83e003 f3a4").c
    for mask, sib in (("83e103", 0x8d), ("83e603", 0xb5), ("83e703", 0xbd)):
        assert not switch(mask + " f3a5", sib=sib).c
    assert not switch("83e003 f3ad").c  # LODSD changes EAX


def test_copy_between_compare_and_guard():
    assert switch("83f903 8bc1 894dfc 7707").c
    for middle in ("8bc2", "668bc1", "41 8bc1", "8bc1 40", "8bc1 b400"):
        assert not switch("83f903 " + middle + " 7707").c
    assert not switch("83f903 8bc1 7707", back=3).c


def test_nonzero_mask_follows_exact_register_and_all_edges():
    code = "f7c703000000 7501 c3 8bc7 83e003 03c8"
    result = switch(code, 1)
    assert result.c and list(result.walk.table_first.values()) == [1]
    for old, new in (("c703", "c603"), ("c703", "c707"), ("75", "74"),
                     ("8bc7", "8bc6"), ("8bc7", "47 8bc7"), ("03c8", "03c1")):
        assert not switch(code.replace(old, new), 1).c
    assert not switch(code, 1, bad=2).c
    assert not switch(code, 1, back=9).c  # discovered case bypasses TEST
    assert switch("f7c703000000 740c 8bc7 83e003", 1).c


@pytest.mark.parametrize("prefix,first,end", [
    ("83e904 7201 c3", -4, 0), ("83f904 7201 c3 f7d9", -3, 1)])
def test_backwards_slots_require_unsigned_borrow_and_closed_interval(prefix, first, end):
    result = switch(prefix, first, end, 0x8d)
    assert result.c and list(result.walk.table_first.values()) == [first]
    assert list(result.walk.table_sizes.values()) == [end]
    for extra in (dict(back=3), dict(bad=first), dict(bad=end-1), dict(offset=4)):
        assert not switch(prefix, first, end, 0x8d, **extra).c
    assert not switch(prefix.replace("72", "7c"), first, end, 0x8d).c


def test_register_mask_must_hold_on_every_path():
    assert switch("ba03000000 23d1", sib=0x95).c
    assert not switch("ba03000000 23d1", sib=0x95, back=5).c
    assert not switch("7405 ba03000000 23d1", sib=0x95).c


@pytest.mark.parametrize("code,sib", [
    ("feca 01eb 80fa03 770d 81e2ff000000", 0x95),
    ("663d0300 770c 25ffff0000", 0x85),
    ("3c03 770c 25ff000000", 0x85),
    ("89c2 31db 83f803 7707", 0x95),
    ("89d0 83fa03 7707", 0x85),
])
def test_narrow_and_equal_index(code, sib):
    res = switch(code, sib=sib)
    assert res.c and list(res.walk.table_sizes.values()) == [4]
    assert "xb_bad_dispatch" in res.c and res.c.count("switch (t)") == 1
    assert not switch(code, sib=sib, bad=3).c
    assert not switch(code, sib=sib, back=len(bytes.fromhex(code))).c


@pytest.mark.parametrize("code,sib", [
    ("80fe03 770d 81e2ff000000", 0x95),  # DH is not DL
    ("3c03 770e fec0 25ff000000", 0x85),
    ("3c03 770c 25ffff0000", 0x85),
    ("89c2 31da 83f803 7707", 0x95),
    ("89c2 b401 83f803 7707", 0x95),
    ("89c2 31db 83f903 7707", 0x95),
    ("89c2 31db 83f803 7700", 0x95),
])
def test_wrong_selector_or_clobber(code, sib):
    assert not switch(code, sib=sib).c


def test_carry_across_float_arithmetic():
    code = "31d2 7201 42 01c0 d8c9 11d2 01c0 d8c1 11d2"
    result = switch(code, end=8, sib=0x95)
    assert result.c and list(result.walk.table_sizes.values()) == [8]
    for old, new in (("31d2", "31db"), ("d8c9", "31c0"), ("d8c1", "dbf1"), ("d8c1", "b201")):
        assert not switch(code.replace(old, new), end=8, sib=0x95).c
    assert not switch(code, end=8, sib=0x95, bad=7).c
    assert not switch(code, end=8, sib=0x95, back=9).c


def test_byte_offset_requires_aligned_scale_and_dominating_guard():
    code = "83f803 770a c1e002"
    res = switch(code, scaled=True)
    assert res.c and list(res.walk.table_sizes.values()) == [4]
    assert "xb_bad_dispatch" in res.c and " & 3u" in res.c
    assert not switch(code, scaled=True, bad=2).c
    assert not switch(code, scaled=True, back=8).c
    assert not switch(code.replace("e002", "e001"), scaled=True).c
    assert not switch(code.replace("f803", "fa03"), scaled=True).c
