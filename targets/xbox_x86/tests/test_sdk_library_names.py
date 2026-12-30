"""Relocation-blind XDK names must survive a check against the loaded image before host dispatch."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "translator"), str(ROOT / "port/tools")]
from xbx86 import workspace
import xbp_bound as bound


def transfer(at, to, opcode=b"\xe8"):
    return opcode + struct.pack("<i", to - at - 5)


def image(body):
    ws = workspace.Workspace.__new__(workspace.Workspace)
    ws.base = 0x1000
    ws.buf = body.ljust(0x100, b"\xcc") + b"\xc3" * 0x200
    ws.sections = [dict(va=a, name=n, vsize=0x100, rawsize=0x100)
                   for a, n in [(0x1000, ".text"), (0x1100, "d3d"), (0x1200, "DSOUND")]]
    ws.functions = {a: {} for a in (0x1000, 0x1080, 0x1100, 0x1120, 0x1200)}
    ws.starts = sorted(ws.functions)
    ws.thunk = (0, 0)
    return ws


class LibraryNames(unittest.TestCase):
    def test_same_bytes_except_relocation(self):
        with tempfile.TemporaryDirectory() as root:
            tsv = Path(root) / "names.tsv"
            tsv.write_text("header\n00001000\t_D3DDevice_Example@0\tD3D8:lib\tobj\t16\tunique\n")
            for target in (0x1080, 0x1100, 0x1101, 0x1200):
                with self.subTest(target=target):
                    ws = image(b"\x50\x51\x52" + transfer(0x1003, target) + b"\xc3")
                    cut, notes = bound.roles(tsv, lambda _: 0)
                    bound.misnamed_thunks(ws, tsv, cut, notes)
                    self.assertIn(0x1000, cut)
                    regs = {0x1000: 0x123}
                    notes.extend(bound.check_library_sections(ws, cut, regs))
                    if target == 0x1100:
                        self.assertEqual(cut[0x1000], ("d3d", 0, "D3DDevice_Example"))
                        self.assertEqual(regs, {0x1000: 0x123})
                        self.assertEqual(notes, [])
                    else:
                        self.assertEqual((cut, regs), ({}, {}))
                        self.assertIn("00001000 D3DDevice_Example", notes[0])
                        self.assertIn(f"target {target:08x}", notes[0])

    def test_ambiguous_sound_constructor(self):
        with tempfile.TemporaryDirectory() as root:
            tsv = Path(root) / "names.tsv"
            tsv.write_text("header\n00001000\t??0Example@@QAE@K@Z\tDSOUND:lib\tobj\t18\tambiguous\n")
            ws = image(bytes.fromhex("8b c1 8b 4c 24 04 89 48 04 c2 04 00"))
            cut, _ = bound.roles(tsv, lambda _: 4)
            self.assertFalse(cut)
            cut.update(bound.wrapper_roles(ws, tsv, lambda _: 4, cut))
            self.assertIn(0x1000, cut)
            self.assertIn("outside DSOUND", bound.check_library_sections(ws, cut, {})[0])
            self.assertFalse(cut)

    def test_no_guess_from_dead_bytes_indirect_or_mixed_edges(self):
        for body in (b"\xc3" + transfer(0x1001, 0x1100), b"\xff\xd0\xc3",
                     transfer(0x1000, 0x1100) + transfer(0x1005, 0x1080) + b"\xc3",
                     transfer(0x1000, 0x1100) + b"\xff\xd0\xc3",
                     transfer(0x1000, 0x1100) + b"\xe9\x01\x00\x01\x00"):
            with self.subTest(body=body):
                cut = {0x1000: ("present", 0, "swap")}
                self.assertEqual(len(bound.check_library_sections(image(body), cut, {})), 1)
                self.assertFalse(cut)

    def test_library_entries_input_and_inlines(self):
        for role, body in (("d3d_create", transfer(0x1000, 0x1100) + transfer(0x1005, 0x1120) + b"\xc3"),
                           ("dsound_create", transfer(0x1000, 0x1200, b"\xe9")), ("xin_state", b"\xc3")):
            cut = {0x1000: (role, 0, "inline"), 0x1100: ("present", 0, "swap"), 0x1200: ("dsound", 0, "sound")}
            self.assertEqual(bound.check_library_sections(image(body), cut, {}), [])
            self.assertEqual(len(cut), 3)

    def test_zero_fill_is_not_an_entry(self):
        ws = image(transfer(0x1000, 0x1120) + b"\xc3")
        ws.sections[1]["rawsize"] = 0x20
        cut = {0x1000: ("d3d", 0, "example")}
        self.assertIn("target 00001120", bound.check_library_sections(ws, cut, {})[0])
        self.assertFalse(cut)
