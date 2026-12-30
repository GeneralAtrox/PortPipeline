"""Synthetic code/data mixtures and negative controls for the Xbox port walker."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "translator"), str(ROOT / "port/tools")]
from xbx86 import boundaries, func, lift, workspace
import xbp_save
import xbp_overlay


def entry(a, source="call"):
    return {"addr": "%08x" % a, "source": source}


def image(code, extra=()):
    ws = workspace.Workspace.__new__(workspace.Workspace)
    ws.base, ws.buf = 0x1000, code
    ws.info = {"entry": ws.base}
    ws.functions = {ws.base: entry(ws.base), **{a: entry(a, "pointer") for a in extra}}
    ws.starts = sorted(ws.functions)
    ws.thunk = (0, 0)
    ws.sections = [{"va": ws.base, "rawsize": len(code), "vsize": len(code)}]
    return ws


def switch(head, slots, tail=b"\xc3\xc3"):
    code = bytes.fromhex(head + " ff 24 85 40 10 00 00") + tail
    return image(code.ljust(64, b"\xcc") + struct.pack("<%dI" % len(slots), *slots))


class SwitchTests(unittest.TestCase):
    def setUp(self):
        port = patch.object(func, "PORT", True)
        port.start()
        self.addCleanup(port.stop)

    def test_nonzero_mask(self):
        ws = switch("83 e0 01 74 07", [0, 0x100d])
        w = func.walk(ws, ws.base)
        self.assertFalse(w.blockers)
        self.assertEqual(w.insns[0x1005].table, [0x100d])

    def test_callback_after_newly_discovered_callee_table(self):
        ws = switch("83 e0 01", [0x100a, 0x100b])
        ws.buf += bytes.fromhex("55 8b ec 5d c3")
        w = func.walk(ws, ws.base)
        self.assertEqual(list(xbp_overlay._table_callbacks(ws, w, {0x1048})), [0x1048])
        self.assertFalse(list(xbp_overlay._table_callbacks(ws, w, set())))
        self.assertFalse(list(xbp_overlay._table_callbacks(ws, w, {0x1044})))

    def test_immediate_callback_after_byte_remap(self):
        ws = switch("83 f8 01 77 0e 0f b6 80 38 10 00 00", [0x1013, 0x1014])
        ws.buf = ws.buf[:56] + bytes.fromhex("00 01 55 8b ec 5d c3 cc") + ws.buf[64:]
        ws = image(ws.buf + bytes(6), (0x1048,))
        with patch.object(workspace, "Workspace", return_value=ws):
            for target in (0x103a, 0x1039, 0x103b):
                ws.buf = ws.buf[:72] + b"\x68" + struct.pack("<I", target) + b"\xc3"
                found, _ = xbp_overlay._after_tables(None, set())
                self.assertEqual(0x103a in found, target == 0x103a)

    def test_zero_slot_reachable(self):
        ws = switch("83 e0 01 75 07", [0, 0x100d])
        self.assertTrue(func.walk(ws, ws.base).blockers)

    def test_constant_arms(self):
        ws = switch("75 04 31 c0 eb 05 b8 01 00 00 00", [0x1012, 0x1013])
        w = func.walk(ws, ws.base)
        self.assertFalse(w.blockers)
        self.assertEqual(w.insns[0x100b].table, [0x1012, 0x1013])

    def test_partial_register_does_not_bound(self):
        ws = switch("75 04 30 c0 eb 05 b8 01 00 00 00", [0x1012, 0x1013])
        self.assertTrue(func.walk(ws, ws.base).blockers)

    def test_compare_and_constant(self):
        ws = switch("75 07 b8 01 00 00 00 eb 05 83 f8 01 77 07", [0x1015, 0x1016])
        self.assertFalse(func.walk(ws, ws.base).blockers)

    def test_case_reentry_invalidates_bounds(self):
        ws = switch("31 c0", [0x1009], b"\x40\xeb\xf6")
        self.assertTrue(func.walk(ws, ws.base).blockers)

    def test_constant_across_stack_store(self):
        ws = switch("6a 01 89 54 24 08 59 39 c8 77 07", [0x1012, 0x1013])
        self.assertFalse(func.walk(ws, ws.base).blockers)

    def test_stack_alias(self):
        ws = switch("6a 01 89 54 24 00 59 39 c8 77 07", [0x1012, 0x1013])
        self.assertTrue(func.walk(ws, ws.base).blockers)

    def test_closed_loop_table(self):
        # push 1 / pop ecx / jmp guard / switch / mov ecx,[edx] / guard / ret
        body = bytes.fromhex("6a 01 59 eb 09 ff 24 85 13 10 00 00 8b 0a 39 c8 76 f3 c3")
        code = body + struct.pack("<II", 0x100c, 0x1012) + b"\xc3"
        ws = image(code, [0x101b])
        self.assertFalse(func.walk(ws, ws.base).blockers)
        self.assertTrue(func.walk(image(code), ws.base).blockers)

    def test_bswap_all_registers(self):
        for n in range(8):
            i = func.decode(bytes([15, 200 + n]), 0, 0x1000)
            self.assertEqual(i.ops, (("r", n, 32),))
            self.assertEqual(i.mn, "bswap")
            self.assertEqual(func.lift_one(i)[1], lift.NONE)
            # Undefined in the ISA. The reference Intel CPU clears the low word.
            word = func.decode(bytes([0x66, 15, 200 + n]), 0, 0x1000)
            self.assertEqual(word.mn, "bswap")
            self.assertEqual(word.ops, (("r", n, 16),))
            self.assertEqual(func.lift_one(word), (lift.wr(word.ops[0], "0u"), lift.NONE))


class BoundaryTests(unittest.TestCase):
    def classify(self, ws, *extra):
        b = boundaries.Boundaries(ws)
        b.observe(ws.base, func.walk(ws, ws.base))
        return b.rejected([*ws.functions.values(), *extra])

    def test_unreferenced_neighbour(self):
        ws = image(bytes.fromhex("c3 90 90 b8 12 34 56 78 c3"))
        self.assertEqual(self.classify(ws, entry(0x1005, "data-entry")), {0x1005: "instruction interior"})

    def test_calls_win(self):
        ws = image(bytes.fromhex("e8 01 00 00 00 b8 00 00 00 00 c3"))
        self.assertFalse(self.classify(ws, entry(0x1006, "lib-start")))

    def test_real_overlap_still_refused(self):
        ws = image(bytes.fromhex("75 01 b8 90 90 90 90 c3"))
        self.assertIn("overlapping instructions", func.walk(ws, ws.base).blockers)

    def test_repeated_all_ones_is_not_an_immediate_callback(self):
        ws = image(b"\xc3" + b"\xff" * 8)
        excluded = self.classify(ws, entry(0x1001, "code-imm"), entry(0x1002, "code-imm"))
        self.assertEqual(excluded, {0x1001: "all-ones constant"})
        self.assertFalse(self.classify(ws, entry(0x1001, "call")))

    def test_call_instruction_inside_switch_data(self):
        ws = image(bytes.fromhex("b8 11 22 33 44 c3 90 90 e8 f4 ff ff ff c3"))
        ws.functions[0x1001] = entry(0x1001)
        candidates = [entry(0x1008, "data-entry"), ws.functions[0x1001]]
        b = boundaries.Boundaries(ws)
        b.observe(ws.base, func.walk(ws, ws.base))
        b.observe(0x1008, func.walk(ws, 0x1008))
        b.tables.append((0x1008, 0x100c, ws.base))
        self.assertEqual(b.rejected(candidates)[0x1001], "call encoded in switch data")
        b.callers[0x1001].add(0x2000)
        self.assertNotIn(0x1001, b.rejected(candidates))

    def test_switch_and_remap(self):
        ws = switch("83 f8 01 77 0e 0f b6 80 38 10 00 00", [0x1013, 0x1014])
        ws.buf = ws.buf[:56] + b"\0\1" + ws.buf[58:]
        self.assertEqual(self.classify(ws, entry(0x1039, "pointer"), entry(0x1040, "after-table")),
                         {0x1039: "switch data", 0x1040: "switch data"})

    def test_skipped_alignment(self):
        ws = image(bytes.fromhex("eb 03 8d 49 00 c3"))
        self.assertIn(0x1004, self.classify(ws, entry(0x1004, "data-entry")))

    def test_callback_after_table_survives_conflicting_decode(self):
        ws = image(bytes.fromhex("c3 00 00 10 00 00 90 90 8b 01 c3"))
        b = boundaries.Boundaries(ws)
        b.tables.append((0x1002, 0x1006, 0x1000))
        b.interior[8] = 1
        for source in ("after-table", "data-entry", "lib-start"):
            self.assertFalse(b.rejected([entry(0x1008, source)]))
        self.assertEqual(b.rejected([entry(0x1003, "after-table")]), {0x1003: "switch data"})

    def test_library_thunk_needs_two_pieces_of_evidence(self):
        ws = image(bytes.fromhex("c3 e9 10 00 00 50 e9 f5 ff ff ff"))
        b = boundaries.Boundaries(ws)
        b.interior[1] = b.interior[6] = 1
        rejected = b.rejected([entry(a, "lib-start") for a in (0x1001, 0x1006)])
        self.assertEqual(rejected, {0x1001: "instruction interior"})

    def test_text_and_numerical_arrays(self):
        ws = image(b"\xc3\xcc" + b"Not enough memory\0" + struct.pack("<64H", *range(64)))
        self.assertEqual(self.classify(ws, entry(0x1002, "immediate"), entry(0x1050, "data-entry")),
                         {0x1002: "string data", 0x1050: "numeric array"})
        self.assertTrue(boundaries.text_word(b"an error!!!\0", 8))
        self.assertTrue(boundaries.text_word("file name".encode("utf-16le"), 8))
        self.assertFalse(boundaries.text_word(b"\0" * 8 + b"!!!\0", 8))


class SaveTests(unittest.TestCase):
    def test_import_controls(self):
        with tempfile.TemporaryDirectory() as tmp:
            src, ref, dst = (Path(tmp) / name for name in ("donor", "local", "copy"))
            original = bytes(20) + b"data"
            src.write_bytes(original)
            ref.write_bytes(original)
            with self.assertRaises(ValueError):
                xbp_save.import_copy(src, dst, example=ref)
            ref.write_bytes(xbp_save.digest(b"real") + b"real")
            xbp_save.import_copy(src, dst, example=ref)
            self.assertEqual(dst.read_bytes(), xbp_save.digest(b"data") + b"data")
            with self.assertRaises(FileExistsError):
                xbp_save.import_copy(src, src, example=ref)
            self.assertEqual(src.read_bytes(), original)

    def test_fixed_records(self):
        with tempfile.TemporaryDirectory() as tmp:
            src, dst = (Path(tmp) / name for name in ("donor", "copy"))
            src.write_bytes((b"payload" + bytes(20)) * 2)
            with self.assertRaises(ValueError):
                xbp_save.import_copy(src, dst, record_size=26)
            xbp_save.import_copy(src, dst, record_size=27)
            self.assertEqual(dst.read_bytes(), (b"payload" + xbp_save.digest(b"payload")) * 2)


if __name__ == "__main__":
    unittest.main()
