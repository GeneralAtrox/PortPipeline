"""PE relocation, callback ownership and position-table regressions."""
import struct
import sys
from pathlib import Path

CORE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CORE.parent / "win32_x86/tools"), str(CORE)]
from find_starts import Finder
from x86core import func
from x86core.workspace import Workspace
from xbref import machine, vectors

BASE = 0x401000


def image(code, reloc=()):
    section = dict(va=BASE, rawsize=len(code), code=True)
    return Finder(code, BASE, [section], BASE, reloc).run()


def test_call_pop_data():
    code = bytes.fromhex("e8 06000000 e8 02000000 cc 5f c3 c3")
    g = image(code)
    assert set(g.ev) == {BASE} and g.tables == {BASE + 5: 6}
    ws = Workspace.__new__(Workspace)
    ws.buf, ws.base, ws.wide, ws.inline_helpers = code, BASE, True, True
    ws.functions, ws.starts = {BASE: {}}, [BASE]
    ws.sections = [dict(va=BASE, vsize=len(code), rawsize=len(code))]
    res = func.translate(ws, BASE)
    assert res.c and set(res.walk.insns) == {BASE, BASE+11, BASE+12}
    m = machine.Machine(code, BASE, vectors.mem_image())
    m.run(machine.Fn(BASE, res.walk.insns, {}, {}), machine.Vec([0]*7, 0, [0]*16, [0]*8, {}))
    assert m.r[7] == m.load(machine.ENTRY_ESP - 4, 4) == BASE + 5
    assert m.r[4] == machine.ENTRY_ESP + 4


def test_global_call_slot():
    code = bytes.fromhex("c705 00405000 15104000 ff15 00405000 c3 11223344 40c3")
    assert BASE+21 in image(code).ev
    assert BASE+21 not in image(code.replace(bytes.fromhex("ff15 00"), bytes.fromhex("ff15 04"))).ev


def test_relocated_arguments_and_copy():
    code = bytes.fromhex("ba 18104000 e8 07000000 c3 112233445566 c3 112233445566 c3")
    assert BASE+24 in image(code, [BASE+1]).ev
    assert BASE+24 not in image(code).ev
    data = bytes.fromhex("be 18104000 f3a5 c3") + bytes(16) + bytes.fromhex("40c3")
    assert BASE+24 not in image(data, [BASE+1]).ev


def test_packed_records():
    code = b"\xc3" + bytes(12) + b"\x40\xc3" + bytes(17)
    data = b"".join(struct.pack("<HI", k, BASE+13) for k in (2, 3))
    sections = [dict(va=BASE, rawsize=32, code=True),
                dict(va=BASE+32, rawsize=12, code=False, flags=0xc0000040)]
    assert BASE+13 in Finder(code+data, BASE, sections, BASE, [BASE+34, BASE+40]).run().ev
