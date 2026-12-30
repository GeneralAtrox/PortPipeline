"""Exercise the reference and the function verdict with a deliberately incomplete switch."""
from collections import Counter
from pathlib import Path
import struct
import sys
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import xb_prepare
import slice_compare
from xbref import machine, vectors

BASE = 0x401000
TABLE = BASE + 0x50
GOOD, MISSED = BASE + 8, BASE + 9
REG = ("r", 0, 32)
SLOT = ("m", None, 0, 4, TABLE, 32)


def reference(pe=False):
    sections = [dict(name=name, va=BASE + i * 32, vsize=32, flags=flags)
                for i, (name, flags) in enumerate([(".text", 0x60000020 if pe else 4),
                                                   (".rdata", 0x40000040 if pe else 2),
                                                   (".data", 0x80000000 if pe else 1)])]
    data = bytearray(96)
    struct.pack_into("<II", data, TABLE - BASE, GOOD, MISSED)
    ws = SimpleNamespace(info={"platform": "win32_x86"} if pe else {}, sections=sections, buf=data, base=BASE)
    return machine.Machine.from_workspace(ws, vectors.mem_image())


def vector(index, pokes):
    return machine.Vec([index] + [0] * 6, 0, [0] * 16, [0] * 8, pokes)


def function(first=None, source=SLOT):
    ins = {BASE + 1: SimpleNamespace(mn="jmp", ops=[source], table=[GOOD], size=1)}
    if first:
        ins[BASE] = SimpleNamespace(mn=first[0], ops=first[1:], size=1)
    for arm in (GOOD, MISSED):
        ins[arm] = SimpleNamespace(mn="ret", ops=[("i", 0)], size=1)
    return machine.Fn(min(ins), ins, {}, {}, end=BASE + 96)


@pytest.mark.parametrize("pe", [True, False])
@pytest.mark.parametrize("offset", [0, 31, 32, 63])
def test_readonly_section_rejects_vector(pe, offset):
    m = reference(pe)
    with pytest.raises(machine.Fault, match="read-only"):
        m.run(function(), vector(0, {BASE + offset: 1}))
    assert not m.over
    m.run(function(), vector(0, {BASE + 64: 1}))
    assert m.over == {BASE + 64: 1}


def test_uncovered_arm_fails_even_when_an_unrelated_load_equals_the_index():
    m = reference()
    other = BASE + 64
    fn = function(("movzx", ("r", 1, 32), ("m", None, None, 1, other, 8)))
    records = ["F 00401000"]
    for i in range(17):
        try:
            m.run(fn, vector(int(i == 16), {other: 1}))
            records.extend(m.result(i))
        except machine.Fault as exc:
            records.append(f"V {i} BAD {exc.why}")
    ref = slice_compare.parse_lines(records)["00401000"]["v"]
    got = {**ref, 16: dict(ok=False, why="default arm fault")}
    assert slice_compare.judge(ref, ref, got, Counter())[0] == "FAIL"
    assert slice_compare.judge_vectors(ref, ref, got, Counter())["counted"] == list(range(17))


@pytest.mark.parametrize("kind", ["direct", "register", "index"])
def test_only_changed_case_or_index_is_discarded_and_reported(kind):
    m, fn, pokes = reference(), function(), {TABLE: MISSED & 255}
    if kind == "register":
        fn = function(("mov", REG, SLOT), REG)
    if kind == "index":
        fn = function(("movzx", REG, ("m", None, None, 1, BASE + 64, 8)))
        pokes = {BASE + 64: 1}
    with pytest.raises(machine.Fault, match="jump table") as error:
        m.run(fn, vector(0, pokes))
    r = dict(addr="00401000", ref=f"F 00401000\nV 0 BAD {error.value.why}\n", ndev=1, nhid=0,
             gen={"why: " + machine.TABLE_POKED: 2}, x87=False, mocked=0)
    assert xb_prepare.summarise(r, None)["table_overwritten"] == 3
    m.run(function(), vector(1, {TABLE + 4: MISSED & 255}))
    assert MISSED in m.hit
