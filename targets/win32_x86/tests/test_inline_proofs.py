"""PE evidence only. All guest instructions and tables here are synthetic."""
import struct
import sys
from pathlib import Path

import pytest

TARGET = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TARGET / "tools"), str(TARGET / "translator")]
from find_starts import Finder
from inline_data import object_kind
from winx86 import cxx, mutable
from winx86.workspace import Workspace
from x86core import func


def section(addr, size, code=True):
    return dict(va=addr, rawsize=size, vsize=size, code=code, flags=0x60000020 if code else 0xc0000040)


def test_data_requires_structure_and_loses_to_control_flow():
    buf = bytearray(b"\xcc"*256)
    buf[:6] = bytes.fromhex("6820100000c3")
    buf[32:52] = b"GetWindow\0DialogBox\0"
    buf[64:76] = struct.pack("<3I", 0x1080, 0x1090, 0x10a0)
    buf[128] = buf[144] = buf[160] = 0xc3
    relocs = {0x1040, 0x1044, 0x1048}
    f = Finder(buf, 0x1000, [section(0x1000, 256)], 0x1000)
    assert not object_kind(f, 0x1040)
    f.run(relocs=relocs)
    assert object_kind(f, 0x1040) == "relocated code pointer array"
    assert 0x1020 in f.literals and 0x1020 not in f.ev
    buf[5:11] = bytes.fromhex("e816000000c3")
    f = Finder(buf, 0x1000, [section(0x1000, 256)], 0x1000).run()
    assert "call" in f.ev[0x1020]


def test_noncontinuable_throw_only(monkeypatch):
    monkeypatch.setattr(func, "PORT", True)
    w = Workspace.__new__(Workspace)
    w.base, w.buf, w.imports = 0x1000, bytearray(b"\xcc"*512), {}
    w.sections = [section(w.base, 256), section(0x1100, 256, False)]
    w.eh_imports = {0x1140: "RaiseException"}
    w.functions = {0x1000: {}, 0x1040: {}}
    w.starts = sorted(w.functions)
    w.buf[:6] = bytes.fromhex("e83b000000c3")
    body = cxx.THROW + struct.pack("<I", 0x1100) + cxx.RAISE + struct.pack("<I", 0x1140) + b"\xc3"
    w.buf[64:64+len(body)] = body
    struct.pack_into("<6I", w.buf, 256, 0xe06d7363, 1, 0, 0, 3, 0x19930520)
    r = func.translate(w, w.base)
    assert r.c and "xb_trap" in r.c and set(r.walk.insns) == {w.base}
    w.buf[260] = 0
    assert 0x1005 in func.walk(w, w.base).insns


def setter_fixture():
    buf = bytearray(b"\xcc"*512)
    buf[:6] = bytes.fromhex("e81b010000c3")
    buf[0x11f:0x134] = bytes.fromhex("c3 558bec508b4508 a344110000 a364110000 58c9c3")
    for start in (0x140, 0x160):
        buf[start-1:start+10] = bytes.fromhex("c3 60 8dbc47 78563412 61 c3")
    return buf, [section(0x1000, 256), section(0x1100, 256, False)]


def test_mutable_setter_only(monkeypatch):
    buf, sections = setter_fixture()
    monkeypatch.setattr(mutable, "PORT", False)
    assert not mutable.prove(buf, 0x1000, sections[1], 0x1120)
    monkeypatch.setattr(mutable, "PORT", True)
    f = Finder(buf, 0x1000, sections, 0x1000).run()
    assert [(a, end) for a, end, _, grade, *_ in f.rows() if grade == "proven"] == [
        (0x1000, 0x1006), (0x1120, 0x1134)]
    assert f.sec(0x1120) is None and not sections[1]["code"]
    assert not mutable.prove(buf, 0x1000, sections[1], 0x1140)
    w = Workspace.__new__(Workspace)
    w.base, w.buf, w.sections, w.imports = 0x1000, buf, sections, {}
    w.functions = {0x1120: {"source": "call+displacement-setter"}}
    w.starts = [0x1120]
    r = func.translate(w, 0x1120)
    assert r.c and "wr32(0x1144u," in r.c and "wr32(0x1164u," in r.c
    buf[0x144] = 0
    assert not func.translate(w, 0x1120).c


@pytest.mark.parametrize("offset,byte", [(0x128, 0x43), (0x12d, 0x44), (0x142, 0x3c),
                                         (0x130, 1), (0x131, 0x90), (0x13f, 0x90)])
def test_misaligned_duplicate_external_or_missing_evidence(monkeypatch, offset, byte):
    monkeypatch.setattr(mutable, "PORT", True)
    buf, sections = setter_fixture()
    buf[offset] = byte
    assert mutable.prove(buf, 0x1000, sections[1], 0x1120) is None
