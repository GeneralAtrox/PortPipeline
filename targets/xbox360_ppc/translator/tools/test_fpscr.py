"""Port FPSCR transfers in synthetic Xenon instruction sequences.

Nearest existing: the translator regression runner uses whole project workspaces.
"""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from xenontranslate.image import XexImage
from xenontranslate.translate import Facts, Signature, translate_function

MFFS = 0xfc00048e
STFD = 0xd801fff8
LWZ = 0x8061fffc
BLR = 0x4e800020
MTFSB1 = 0xffa0004c  # Set FPSCR bit 29.


class FpscrTests(unittest.TestCase):
    def translate(self, *words):
        start = 0x1000
        data = b"".join(w.to_bytes(4, "big") for w in words)
        end = start + len(data)
        image = XexImage(data, start, [(start, end, True)], port=True)
        src, ft = translate_function(image, start, Signature.generic_for(start),
                                     Facts(port=True), [(start, end)], returns={start: "r"})
        self.assertNotIn("fpscr", ft.uncarried)
        return src

    def test_mffs_reads_thread_state(self):
        src = self.translate(MFFS, STFD, LWZ, BLR)
        self.assertIn("tc_ldfpscr(", src)
        self.assertNotIn("tc_stfpscr(", src)

    def test_partial_write_survives_dead_assignment_pass(self):
        src = self.translate(MTFSB1, 0x38600000, BLR)
        self.assertIn("tc_ldfpscr(", src)
        self.assertIn("tc_stfpscr(", src)

    def test_call_between_write_and_read(self):
        src = self.translate(MTFSB1, 0x48000101, MFFS, STFD, LWZ, BLR)
        call = src.index("tc_call(")
        self.assertLess(src.index("tc_stfpscr("), call)
        self.assertGreater(src.rindex("tc_ldfpscr("), call)

    def test_unrelated_function_needs_no_transfers(self):
        self.assertNotIn("fpscr", self.translate(0x38600001, BLR))


if __name__ == "__main__":
    unittest.main()
