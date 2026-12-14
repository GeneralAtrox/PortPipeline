"""Synthetic donor imports, with no disc or save data required.

Nearest existing: port/tools/launcher_test.py - tests migration of existing
SBUP files, not decoding exports or native backup RAM.
"""
from struct import pack
import unittest

if __package__:
    from .sat_backup import decode, encode
else:
    from sat_backup import decode, encode


def raw_image():
    ram = bytearray(32768)
    ram[:64] = b"BackUpRam Format" * 4
    # Fifteen block numbers fill the head. A sixteenth and the terminator
    # are in block 20, then 56 bytes there and 60 in each of blocks 19..5.
    payload = bytes(range(239)) * 4
    ram[128:162] = (b"\x80\0\0\0EXAMPLE_001\1Test data " +
                    pack(">II", 321, len(payload)))
    ram[162:192] = pack(">15H", *range(20, 5, -1))
    ram[1284:1344] = pack(">HH", 5, 0) + payload[:56]
    for i, block in enumerate(range(19, 4, -1)):
        ram[block * 64 + 4:block * 64 + 64] = payload[56 + 60 * i:116 + 60 * i]
    return ram, payload


class ImportTest(unittest.TestCase):
    def test_fragmented_and_interleaved(self):
        ram, payload = raw_image()
        bus = bytearray(b"\xff" * 65536)
        bus[1::2] = ram
        directory = b"EXAMPLE_001\0Test data \0\1" + pack(">IIH", 321, len(payload), 17)
        expected = b"SBUP" + pack(">I", 1) + directory + pack(">I", len(payload)) + payload
        for data in (ram, bus):
            self.assertEqual(encode(decode(bytes(data))), expected)

    def test_bad_chain(self):
        for block in (1, 2, 20, 512):
            ram, _ = raw_image()
            ram[1284:1286] = pack(">H", block)
            with self.assertRaisesRegex(ValueError, "continuation"):
                list(decode(ram))

    def test_bup(self):
        directory = b"EXAMPLE_001\0" + bytes(16) + pack(">IH", 3, 1)
        data = b"Vmem" + bytes(12) + directory + bytes(14) + b"abc"
        self.assertEqual(list(decode(data)), [(directory, b"abc")])
        with self.assertRaisesRegex(ValueError, "length"):
            list(decode(data[:-1]))
        with self.assertRaisesRegex(ValueError, "duplicate"):
            encode(list(decode(data)) * 2)

    def test_wrong_console(self):
        with self.assertRaisesRegex(ValueError, "PlayStation"):
            list(decode(b"123-456-STD".ljust(3904, b"\0") + b"MC"))


if __name__ == "__main__":
    unittest.main()
