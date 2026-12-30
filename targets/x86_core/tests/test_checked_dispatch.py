"""Unproved selectors are port-only. Check the emitted fault path as well as the walk."""
from pathlib import Path
import shutil
import struct
import subprocess
import sys

import pytest

CORE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(CORE / "translator"))
from x86core import func
from x86core.workspace import Workspace

BASE, TABLE = 0x401000, 0x401040


def fixture(words=(8, 0, 14, 8), flags=0x60000020):
    ws = Workspace.__new__(Workspace)
    ws.info = {"platform": "win32_x86"}
    ws.functions, ws.starts = {BASE: {}}, [BASE]
    ws.base, ws.wide = BASE, True
    code = b"\xff\x24\x85" + struct.pack("<I", TABLE) + b"\xcc"
    code += bytes.fromhex("b8 11000000 c3 b8 22000000 c3")
    ws.buf = code.ljust(64, b"\xcc") + b"".join(struct.pack("<I", BASE+x if x else 0) for x in words)
    ws.sections = [dict(va=BASE, rawsize=len(ws.buf), vsize=len(ws.buf), flags=flags, code=True)]
    return ws


def test_strict_judge_and_section(monkeypatch):
    monkeypatch.setattr(func, "PORT", False)
    assert not func.translate(fixture(), BASE).c
    monkeypatch.setattr(func, "PORT", True)
    for ws in [fixture(flags=0xe0000020), fixture(flags=0), fixture((0, 8)), fixture((9, 8))]:
        assert not func.translate(ws, BASE).c
    ws = fixture()
    ws.sections[0]["rawsize"] -= 6
    assert func.walk(ws, BASE).checked[BASE] == [(BASE+8,)]
    ws = fixture((8, 14, 8))
    # A second indexed jump in a case delimits the first table.
    ws.buf = ws.buf[:14] + b"\xff\x24\x8d" + struct.pack("<I", TABLE+8) + ws.buf[21:]
    result = func.translate(ws, BASE)
    assert result.c and len(result.walk.checked[BASE]) == 2
    assert result.walk.checked[BASE+14] == [(BASE+8,)]


@pytest.mark.parametrize("stop", [0x400, -1, 0])
def test_table_end(monkeypatch, stop):
    monkeypatch.setattr(func, "PORT", True)
    ws = fixture((8, 14, stop, 0, 8))
    assert func.walk(ws, BASE).checked[BASE] == [(BASE+8,), (BASE+14,)]


@pytest.mark.skipif(not shutil.which("cl"), reason="MSVC developer prompt required")
def test_compiled_index_target_pair(monkeypatch, tmp_path):
    monkeypatch.setattr(func, "PORT", True)
    r = func.translate(fixture(), BASE)
    assert r.c and "xb_calli" not in r.c
    (tmp_path/"dispatch.c").write_text(r.c + r"""
static u32 value, reads, traps;
u32 rd32(u32 a) { ++reads; return a >= 0x401040 && a < 0x401050 ? value : 0; }
void xb_tick(XbCpu *c, u32 sp) { (void)c; (void)sp; }
void xb_trap(XbCpu *c, u32 site, u32 kind)
{
    (void)c;
    if (site == 0x401000 && kind == 0xBAD00001u) ++traps;
}
static int run(u32 i, u32 word, u32 answer)
{
    XbCpu cpu = {0};
    cpu.eax = i;
    value = word;
    reads = traps = 0;
    xb_fn_00401000(&cpu);
    return reads != (u32)(i < 4) || traps != (u32)(answer == 0)
        || (answer ? cpu.eax != answer || cpu.esp != 4 : cpu.eax != i || cpu.esp != 0);
}
int main(void)
{
    return run(0, 0x401008, 17) || run(2, 0x40100e, 34) || run(3, 0x401008, 17)
        || run(1, 0, 0) || run(1, 0x401008, 0) || run(4, 0x401008, 0)
        || run(0x40000000, 0x401008, 0) || run(0xffffffff, 0, 0)
        || run(0, 0x40100e, 0) || run(0, 0xdeadbeef, 0);
}
""")
    subprocess.run(["cl", "/nologo", "/W4", "/WX", "/fp:strict", "/DW32_PORT=1", f"/I{CORE/'runtime'}",
                    f"/I{CORE.parent/'win32_x86/runtime'}", "dispatch.c"], cwd=tmp_path, check=True)
    subprocess.run([tmp_path/"dispatch.exe"], cwd=tmp_path, check=True)


def test_case_only_helper(monkeypatch):
    monkeypatch.setattr(func, "PORT", True)
    ws = fixture()
    # The helper at +32 is absent from discovery. It returns to +13.
    ws.buf = ws.buf[:8] + bytes.fromhex("e8 13000000") + ws.buf[13:32] + b"\xc3" + ws.buf[33:]
    ws.blockers = lambda _, w: {"missing call": 1} if w.calls else {}
    r = func.translate(ws, BASE)
    assert r.c and r.walk.inlined[BASE+32] == {BASE+13}
    ws.buf = ws.buf[:32] + b"\x0f\x0b" + ws.buf[34:]
    assert not func.translate(ws, BASE).c


def test_initialized_vector(monkeypatch):
    monkeypatch.setattr(func, "PORT", True)
    ws = fixture()
    start, table = BASE+80, BASE+128
    code = bytearray(144)
    code[:5] = b"\xe9" + struct.pack("<i", 75)
    for k in range(4):
        struct.pack_into("<2sII", code, 16+k*10, b"\xc7\x05", table+4*k, BASE)
    code[56:58] = b"\xeb\x16"
    code[80:90] = bytes.fromhex("83e003 ff2485") + struct.pack("<I", table)
    ws.buf = bytes(code)
    ws.functions = {BASE: {}, BASE+16: {}, start: {}}
    ws.starts = sorted(ws.functions)
    ws.sections = [dict(va=BASE, rawsize=128, vsize=128, flags=0x60000020, code=True),
                   dict(va=table, rawsize=16, vsize=16, flags=0xc0000040, code=False)]
    r = func.translate(ws, start)
    assert r.c and r.walk.checked[start+3] == [(BASE,)]*4
    code[22] = 1  # inside the handler's opening jump
    ws.buf = bytes(code)
    assert not func.translate(ws, start).c


def test_writable_inline_remap_requires_adjacent_evidence(monkeypatch):
    monkeypatch.setattr(func, "PORT", True)
    ws = fixture((24, 30), flags=0xe0000020)
    prefix = b"\x0f\xb6\x81" + struct.pack("<I", TABLE+8) + ws.buf[:7]
    ws.buf = prefix.ljust(24, b"\xcc") + ws.buf[8:20] + ws.buf[36:] + bytes([0, 1])
    ws.sections[0].update(rawsize=len(ws.buf), vsize=len(ws.buf))
    r = func.translate(ws, BASE)
    assert r.c and r.walk.checked[BASE+7] == [(BASE+24,), (BASE+30,)]
    assert "0xBAD00001u" in r.c
    ws.buf = ws.buf[:-1] + b"\x02"
    assert not func.translate(ws, BASE).c


def test_writable_sibling_needs_matching_proven_width(monkeypatch):
    monkeypatch.setattr(func, "PORT", True)
    ws = fixture((16, 20, 32, 38), flags=0xe0000020)
    # cmp eax,1 / ja default / jmp [eax*4+table], two paths to a reload.
    prefix = bytes.fromhex("83f801 7707") + ws.buf[:7] + bytes.fromhex("c3 cccccc eb02 cccc")
    code = prefix + bytes.fromhex("8b4508 ff2485") + struct.pack("<I", TABLE+8)
    ws.buf = code.ljust(32, b"\xcc") + ws.buf[8:20] + ws.buf[44:]
    r = func.translate(ws, BASE)
    assert r.c and r.walk.checked[BASE+23] == [(BASE+32,), (BASE+38,)]
    ws.buf = ws.buf[:-4] + bytes(4)
    assert not func.translate(ws, BASE).c
