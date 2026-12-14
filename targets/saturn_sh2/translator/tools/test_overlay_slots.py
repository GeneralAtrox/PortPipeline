"""Exercise the port's PC-relative loads with a synthetic SH-2 function.

Nearest existing: test_cfgsearch.py - tests layout, not instruction emission or port flags.
"""
import contextlib
import io
import pathlib
import struct
import sys
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import overlay  # noqa: E402
from sh2translate.constin import const_in  # noqa: E402


class LiveSlots(unittest.TestCase):
    def translate(self, initial=0, port=True, middle=0x8F00):
        # Read the slot, dereference it and return. Another routine loads the slot's
        # address in r2 and writes through it in the delayed branch's slot.
        data = struct.pack(">4HI4HI", 0xD101, 0x6012, 0x000B, 0x0009,
                           initial, 0xD201, middle, 0x2282, 0x0009, 0x06000008)
        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            (root / "test.bin").write_bytes(data)
            (root / "entries").write_text("06000000\n")
            argv = ["overlay.py", "--load", "06000000", "--range", "06000000", "06000008",
                    "--image", str(root / "test.bin"), "--bodies", str(root / "entries"),
                    "--out", d, "--simplify", "shift,const,copy,params,struct"]
            if port:
                argv.append("--call-sites")
            with patch.object(sys, "argv", argv), contextlib.redirect_stdout(io.StringIO()):
                overlay.main()
            return (root / "c/06000000.c").read_text()

    def test_load_and_dereference(self):
        for text in (self.translate(), self.translate(initial=0x06002000)):
            self.assertIn("r1 = rd32(0x06000008u);", text)
            self.assertIn("r0 = rd32(r1);", text)

    def test_clobber_branch_without_slot_and_judge_keep_constants(self):
        for text in (self.translate(middle=0xE200), self.translate(port=False),
                     self.translate(middle=0x8B00)):
            self.assertNotIn("rd32(0x06000008u)", text)

    def test_mova_targets_written_slot(self):
        # MOVA at +0 targets +12, MOV.L at +4 reads the same slot.
        for op, slots in [(0x2042, {0x0600000c}), (0x2142, set()), (0xe000, set())]:
            data = struct.pack(">6HI", 0xc702, op, 0xd101, 0x000b, 0x0009, 0, 0)
            self.assertEqual(overlay.writable_slots(overlay.Image(data, 0x06000000)), slots)

    def test_mutable_jump_source_is_unknown(self):
        data = struct.pack(">4HI", 0xd101, 0x412b, 0x0009, 0, 0x06000000)
        ft = overlay.PortTranslator(overlay.Image(data, 0), 0, None, None)
        ft.live_slots = {8}
        self.assertEqual(ft.symexec(0, 2)["r1"], ("?",))
        ft.live_slots = set()
        self.assertEqual(ft.symexec(0, 2)["r1"], ("c", 0x06000000))

    def test_inline_offsets_stay_in_function(self):
        data = struct.pack(">8H", 0x412b, 9, 4, 8, 0x000b, 9, 0x000b, 9)
        ft = overlay.PortTranslator(overlay.Image(data, 0), 0, None, None)
        args = ft.img.insn(0), 2, 4, 4
        self.assertIsNone(ft.own_table(*args))
        ft.call_sites = True
        self.assertEqual(ft.own_table(*args), [8, 12])
        ft.entries.add(12)
        self.assertIsNone(ft.own_table(*args))

    def test_reconverging_constant_and_conflict(self):
        # A loop through a diamond should visit each incoming edge once.
        v = ("x", "r3", 1, 0)
        values = {0: ("c", 7)}
        succ = {0: [2], 2: [4, 6], 4: [8], 6: [8], 8: [2]}
        visits = []
        def execute(b, end):
            visits.append(b)
            return {"r3": values.get(b, v)}
        tr = SimpleNamespace(succ=succ, entry=0, pr_targets=set(), block_start=lambda p: p,
                             insns={p: SimpleNamespace(op="nop", delayed=False) for p in succ},
                             symexec=execute)
        self.assertEqual(const_in(tr, 8, v), ("c", 7))
        self.assertEqual(len(visits), 6)
        values[6] = ("c", 9)
        self.assertEqual(const_in(tr, 8, v), v)
