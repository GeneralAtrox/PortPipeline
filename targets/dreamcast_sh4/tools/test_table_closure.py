"""Constant switches and folded data in Dreamcast main and overlay generation."""
from pathlib import Path
import struct
import sys
from types import SimpleNamespace

import pytest

TARGET = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TARGET / "translator"), str(TARGET.parents[1] / "port/tools")]
import dc_table_check
import overlay_same
from sh4translate.translate import FunctionTranslator, Image, Signature, TargetFacts, TranslateError

PC = 0x8c010000
RET = (0x000b, 0x0009)


def fixture(mirror, complete, written=()):
    # mov.l @(1,PC),r3; mov.l @(r0,r3),r3; jmp @r3; nop. Backward
    # case targets and a final block beyond the table, as in SHC block moves.
    base = PC & 0x1fffffff if mirror else PC
    raw = struct.pack("<4HI6H2I2H", 0xd301, 0x033e, 0x432b, 9, base + 24,
                      *RET, *RET, *RET, base + 12, base + 16, *RET)
    body = [(PC, PC + 7), (PC + 32, PC + 35)]
    if complete:
        body.append((PC + 12, PC + 19))
    return FunctionTranslator(Image(raw, PC), PC, Signature.generic(PC), TargetFacts(),
                              body, entries={PC}, written=written)


@pytest.mark.parametrize("mirror", [True, False])
def test_owned_cases_emit_labels(mirror):
    tr = fixture(mirror, True)
    dc_table_check.check(tr)
    assert tr.switches[PC + 4] == [PC + 12, PC + 16]
    tr.cur = PC + 4
    lines, _ = tr.emit_branch_body(tr.insns[PC + 4], tr.insns[PC + 6], {})
    text = "\n".join(lines)
    for offset in (12, 16):
        assert f"case 0x{PC + offset:08x}u: goto" in text
        assert (f"case 0x{PC + offset - 0x80000000:08x}u: goto" in text) == mirror


@pytest.mark.parametrize("mirror", [True, False])
def test_generation_refuses_cached_translation_with_no_cases(tmp_path, mirror):
    tr = fixture(mirror, False)
    binary = tmp_path / "input.bin"
    binary.write_bytes(tr.img.data)
    bodies = tmp_path / "function_bodies.txt"
    bodies.write_text("".join(f"{PC:x} {a:x} {b+1:x}\n" for a, b in tr.body))
    meta = dict(blocks=[[f"{a:x}", f"{b:x}"] for a, b in tr.body], name="fn_8c010000",
                signature="void fn_8c010000(void)", params=[], ret="void")
    paths = SimpleNamespace(TARGET=TARGET, HARNESS=tmp_path, STATE=tmp_path, ROOT=tmp_path,
                            FUNCTION_BODIES=bodies, config=lambda: dict(binary_path=binary),
                            read_json=lambda _: meta)
    with pytest.raises(SystemExit, match="8c010004 has unowned interior target 8c01000c"):
        dc_table_check.verify(paths, ["8c010000"])
    dc_table_check.verify(paths, [])  # replaced by an SDK or native implementation
    with bodies.open("a") as f:
        f.write("8c010000 8c01000c 8c010014\n")
    dc_table_check.verify(paths, ["8c010000"])


def test_mutable_table_and_real_tail_entries_are_allowed():
    dc_table_check.check(fixture(True, False, written={PC + 24}))
    tr = fixture(True, False)
    tr.entries.update([PC + 12, PC + 16])
    dc_table_check.check(tr)


def test_extent_must_not_stop_after_two_good_entries():
    tr = fixture(False, True)
    tr.img.data = tr.img.data[:32] + struct.pack("<I2H", PC + 20, *RET)
    tr.body[1] = (PC + 36, PC + 39)
    with pytest.raises(TranslateError, match="unowned interior target 8c010014"):
        dc_table_check.check(tr)


def test_bounded_mirror_table():
    tr = fixture(True, True)
    tr.bound = lambda *_: (2, 4, 0)
    dc_table_check.check(tr)
    assert tr.resolve_table(PC + 4) == [PC + 12, PC + 16]


def test_bounded_switch_cannot_silently_drop_one_case():
    tr = fixture(False, False)
    tr.body.append((PC + 12, PC + 15))
    tr.resolve_table = lambda _: [PC + 12, PC + 16]
    with pytest.raises(TranslateError, match="unowned interior target 8c010010"):
        dc_table_check.check(tr)


@pytest.mark.parametrize("change", [8, 24, 28])
def test_equal_overlay_instructions_with_different_folded_data(change):
    raw = fixture(True, True).img.data
    other = bytearray(raw)
    other[change] ^= 2
    blocks, ranges = [(PC, PC + 8)], [(PC, PC + len(raw))]

    def own(a, n):
        return raw[a - PC:a - PC + n]

    def rival(a, n):
        return other[a - PC:a - PC + n]

    data = overlay_same.folded(own, ranges, {PC: blocks})
    assert overlay_same.same(own, own, blocks, data, ranges)
    assert not overlay_same.same(own, rival, blocks, data, ranges)


def test_only_rebased_pointer_to_same_slot_offset_is_equivalent():
    home, rival = (PC, PC + 128), (PC + 256, PC + 384)
    assert overlay_same.moved(PC + 8, PC + 264, home, rival)
    assert not overlay_same.moved(PC + 8, PC + 268, home, rival)
