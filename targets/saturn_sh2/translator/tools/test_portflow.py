"""Synthetic instruction and CFG tests for Saturn port translation.

Nearest existing: test_overlay_slots.py covers writable data loads. These
cases branch through those loads and exercise exception and delay slots.
"""
import pathlib
import struct
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from overlay import Image, PortTranslator, Signature, TargetFacts, TranslateError, writable_slots


def function(words, port=True):
    img = Image(struct.pack(f">{len(words)}H", *words), 0)
    ft = PortTranslator(img, 0, Signature.generic(0), TargetFacts(), comments=False)
    ft.call_sites = ft.count_steps = port
    ft.live_slots = writable_slots(img)
    return ft


class PortFlowTests(unittest.TestCase):
    def test_trapa_has_no_delay_and_keeps_interrupted_state(self):
        for vector in (0, 32, 33, 34, 35, 63, 64, 255):
            with self.subTest(vector=vector):
                ft = function([0x0018, 0xc300 | vector, 0x000b, 0x0029])
                src = ft.translate()
                self.assertEqual(ft.succ[2], [4])
                self.assertEqual(ft.slots, {6})
                self.assertIn(f"sat_default_trapa(0x{vector:02x}u, 0x00000002u, r15,", src)
                self.assertIn("SAT_RESUME_SH2(0x00000002u,", src)
                self.assertIn("pr, mach, macl, r0, r1, r2, r3", src)
                self.assertIn("r12, r13, r14, r15);", src)
                self.assertLess(src.index("tc_steps(1, 0)"), src.index("sat_default_trapa"))
                self.assertIn("tc_steps(3, 3)", src)

    def test_trapa_refused_in_delay_slot_and_judge(self):
        with self.assertRaisesRegex(TranslateError, "slot-illegal"):
            function([0x000b, 0xc321]).translate()
        with self.assertRaisesRegex(TranslateError, "unsupported instruction"):
            function([0xc321, 0x000b, 9], port=False).translate()

    def test_only_referenced_pool_ends_call(self):
        ft = function([0x9002, 9, 0x410b, 9, 0x0620])
        ft.discover()
        self.assertEqual(ft.fall_out, {4: 8})
        self.assertNotIn(8, ft.primary)
        with self.assertRaisesRegex(TranslateError, "unsupported instruction"):
            function([9, 9, 0x410b, 9, 0x0620]).discover()

    def test_writable_slot_keeps_target_before_delay_slot(self):
        # MOVA target, copy to r1, MOVA slot, store, load, jump and overwrite r0.
        ft = function([0xc704, 0x6103, 0xc702, 0x2012, 0xd001, 0x402b, 0xe001, 9, 0, 0, 11, 9])
        ft.promoted = True
        src = ft.translate()
        self.assertEqual(ft.switches[10], [20])
        self.assertIn("sat_peek32(0x00000010u)", src)
        self.assertLess(src.index("g_ = r0"), src.index("r0 = 0x1u"))
        self.assertIn("SAT_RESUME_SH2(g_", src)

    def test_unresolved_writable_slot_stays_interpreted(self):
        ft = function([0xc702, 0x2042, 0xd001, 0x402b, 9, 9, 0, 0])
        with self.assertRaisesRegex(TranslateError, "unresolved shared-frame"):
            ft.discover()

    def test_masked_records_chain_and_bad_target(self):
        # r1 = (r2 & 1) * 8 + 32. Two jumps consume successive record words.
        code = [0xc706, 0x402a, 0xe101, 0x2129, 0x4108, 0x4100, 0xc704, 0x310c,
                0x6316, 0x432b, 9, 0x6316, 0x432b, 9, 11, 9]
        for last in (52, 53, 128):
            ft = function(code + [0, 22, 0, 48, 0, 22, 0, last, 11, 9, 11, 9])
            if last != 52:
                with self.assertRaisesRegex(TranslateError, "unresolved shared-frame"):
                    ft.discover()
                continue
            ft.discover()
            self.assertEqual(ft.switches, {18: [22], 24: [48, 52]})
            self.assertEqual(ft.pr_targets, {28})
