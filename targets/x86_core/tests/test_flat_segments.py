"""Guest selectors and raw execution under a user-mode GDT."""
from pathlib import Path
import json
import sys

import pytest

CORE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CORE), str(CORE / "tools"), str(CORE / "translator")]
from x86core import func
from x86core.decode import decode, Undecodable
from x86core.workspace import Workspace
from xbref import machine, vectors

BASE = 0x401000
CASES = ["06 07", "0e 58", "16 17", "1e 1f", "0fa0 0fa1", "0fa8 0fa9",
         "6606 6607", "6616 6617", "661e 661f", "660fa0 660fa1", "660fa8 660fa9",
         "8cc8 8cd1 8cda 8ce3 8ced", "668cd8 668cc1", "8c1f 8e07 0f0027",
         "8cd8 8ec0 0f00e0", "31c0 8ee8 0f00e0", "b8ffff0000 0f00e0",
         "8c5f04 c407 8cc1", "8ce0 8ee0 64a100000000",
         "8c1f 8e27 8ce0", "8c1f 8e2f 8ce8", "8c1f 8e17 8cd0",
         "8c1f 8e1f 8cd8", "8c1f 8e07 8cc0"]


def sample(code):
    ws = Workspace.__new__(Workspace)
    ws.buf, ws.base, ws.wide, ws.threads = code, BASE, True, True
    ws.functions, ws.starts = {BASE: {}}, [BASE]
    ws.sections = [dict(va=BASE, vsize=len(code), rawsize=len(code))]
    res = func.translate(ws, BASE)
    assert res.c, res.blockers
    v = machine.Vec([0x12345678, 2, 3, 4, 5, 6, machine.SCR_BASE+1], 0x895, [0]*16, [0]*8)
    m = machine.Machine(code, BASE, vectors.mem_image())
    m.run(machine.Fn(BASE, res.walk.insns, {}, {}), v)
    return m, v


@pytest.mark.parametrize("code", CASES)
def test_user_mode_raw(code, tmp_path):
    pytest.importorskip("unicorn")
    from raw_x86_oracle import Oracle
    from raw_x86_inputs import vectors as inputs
    import slice_compare
    blob = bytes.fromhex(code + " c3")
    m, v = sample(blob)
    (tmp_path/"image.bin").write_bytes(blob)
    (tmp_path/"image.json").write_text(json.dumps(dict(base=BASE, image_size=len(blob))))
    (tmp_path/"state").mkdir()
    (tmp_path/"state/xb_mem.bin").write_bytes(vectors.mem_image())
    label = "F %08x" % BASE
    raw = Oracle(tmp_path).execute(*next(inputs([label, *v.lines(0)]))[1])
    answer = slice_compare.parse_lines([label, *m.result(0)])["%08x" % BASE]["v"][0]
    assert slice_compare.diff(answer, raw) is None


@pytest.mark.parametrize("code", ["31c0 8ed0", "31c0 8ec0 268b07", "31c0 8ee0 64a100000000",
                                 "b82b000000 8ed8", "b81b000000 8ed0", "b8ffff0000 8ec0"])
def test_invalid(code):
    with pytest.raises(machine.Fault, match="segment"):
        sample(bytes.fromhex(code + " c3"))


def test_width_and_encoding():
    with pytest.raises(Undecodable):  # truncated VEX, never register LES
        decode(bytes.fromhex("c4c0"), 0, BASE)
    for raw in ("8ec8", "8cf0", "0f00c0", "66c407"):
        assert decode(bytes.fromhex(raw), 0, BASE).mn is None
    assert sample(bytes.fromhex("668cd8 c3"))[0].r[0] == 0x12340023
    assert sample(bytes.fromhex("8cd8 c3"))[0].r[0] == 0x23
    for raw, size in (("1e1f", 4), ("661e661f", 2)):
        m, _ = sample(bytes.fromhex(raw + "c3"))
        assert m.wset == {machine.ENTRY_ESP-size, machine.ENTRY_ESP-size+1}
