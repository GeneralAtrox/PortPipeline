"""Synthetic Xbox 360 switches with out-of-line byte and halfword offsets."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "translator"))
from xenontranslate.image import XexImage
from xenontranslate.translate import Facts, Signature, translate_function

import xb_join

BASE = 0x1000
BLR = 0x4E800020
BCTR = 0x4E800420
NOP = 0x60000000


def pack(words):
    return b"".join(w.to_bytes(4, "big") for w in words)


class OffsetSwitchTests(unittest.TestCase):
    def translate(self, words, table):
        end = BASE + 4 * len(words)
        data = pack(words).ljust(0x100, b"\0") + table
        image = XexImage(data, BASE, [(BASE, end, True), (0x1100, BASE + len(data), False)], port=True)
        _, ft = translate_function(image, BASE, Signature.generic_for(BASE),
                                   Facts(port=True), [(BASE, end)], returns={BASE: "r"})
        return ft.tables.get(BASE + 4 * words.index(BCTR))

    def test_index_loaded_in_dispatch_block(self):
        # lwz r11,4(r1); lis/addi table; slwi; lhzx; lis/addi case base; add; mtctr; nop; bctr
        words = [0x81610004, 0x3D800000, 0x398C1100, 0x5560083C, 0x7C0C022E,
                 0x3D800000, 0x398C102C, 0x7D8C0214, 0x7D8903A6, NOP, BCTR,
                 0x38600007, BLR, 0x38600003, BLR]
        self.assertEqual(self.translate(words, b"\0\0\0\x08\xff\xff"), [0x102C, 0x1034])
        self.assertFalse(self.translate(words, b"\0\0\0\x09\xff\xff"))

    def split(self, base=0x1030, branch=0x4181003C):
        # cmplwi r6,1; bgt default; lbzx from 1100; dispatch into the adjacent catalogue entry.
        return [0x28060001, branch, 0x3D800000, 0x398C1100, 0x7C0C30AE, 0x3D800000,
                0x398C0000 | base, 0x7D8C0214, 0x7D8903A6, NOP, NOP, BCTR,
                0x38600007, BLR, 0x38600003, BLR, 0x38600000, BLR]

    def join(self, words):
        return xb_join.join({BASE: [(BASE, 0x1030)], 0x1030: [(0x1030, 0x1048)]}, pack(words), BASE)

    def test_adjacent_cases(self):
        words = self.split()
        self.assertEqual(self.join(words), {BASE: (BASE, 0x1048)})
        self.assertEqual(self.translate(words, b"\0\x08"), [0x1030, 0x1038])

    def test_unrelated_entry(self):
        self.assertEqual(self.join(self.split(base=0x1048)), {})
        self.assertEqual(self.join(self.split(branch=NOP)), {})
        self.assertEqual(self.join(self.split(branch=0x4800003C)), {})
        self.assertEqual(self.join(self.split(branch=0x4800002D)), {})


if __name__ == "__main__":
    unittest.main()
