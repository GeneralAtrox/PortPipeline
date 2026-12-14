"""Check N64 Wave 1.5 save, accessory and audio behavior without a ROM."""

import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

TARGET = Path(__file__).resolve().parents[1] / "targets/n64_mips"
sys.path.insert(0, str(TARGET / "port/tools"))
import static_blocks
from build_host import base, compile_in


class Wave15(unittest.TestCase):
    def test_save(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "file.eep"
            subprocess.run([sys.executable, TARGET / "tools/sm64_test_save.py", path], check=True)
            data = path.read_bytes()
        self.assertEqual(len(data), 512)
        for offset, size, magic in [(i*56, 56, b"DA") for i in range(8)] + [
                (448, 32, b"HI"), (480, 32, b"HI")]:
            block = data[offset:offset+size]
            self.assertEqual(block[-4:-2], magic)
            self.assertEqual(int.from_bytes(block[-2:], "big"), sum(block[:-2]) & 65535)
        self.assertEqual(data[:56], data[56:112])
        self.assertEqual(data[448:480], data[480:])
        self.assertEqual((data[8] & 31).bit_count() +
                         sum((b & 127).bit_count() for b in data[12:37]), 120)
        for i in range(2, 8):
            self.assertEqual(data[56*i:56*i+52], bytes(52))

    def test_overlay_guards(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(static_blocks, "compile_in"):
            folder = Path(tmp)
            trace = folder / "overlays.bin"
            trace.write_bytes(b"".join(struct.pack("<II", pc, word) for pc, word in [
                (0x80001000, 0x0c000440), (0x80001004, 0x24420001),
                (0x80001000, 0x0c000480), (0x80001004, 0x24420002)]))
            static_blocks.generate([trace], folder)
            code = (folder / "native/unit0.c").read_text()
        self.assertEqual(code.count("case 0x80001000u:"), 1)
        for word in ("c000440", "c000480", "24420001", "24420002"):
            self.assertIn("0x" + word + "u", code)
        self.assertNotIn("return 2; c->pc=", code)

    def test_pif_and_interleave(self):
        runtime = TARGET / "port/runtime"
        sources = [Path(__file__).with_suffix(".c"), runtime / "n64_si_pif.c",
                   runtime / "n64_save.c", runtime / "n64_audio_hle.c"]
        with tempfile.TemporaryDirectory() as tmp:
            compile_in(Path(tmp), [
                'cl /nologo /std:c11 /O2 /Gy /W4 /WX /fp:strict /D_CRT_SECURE_NO_WARNINGS '
                f'/I"{TARGET / "runtime"}" /I"{runtime}" /I"{base}" /Feprobe.exe '
                + " ".join(f'"{s}"' for s in sources) + " /link /OPT:REF",
                r'.\probe.exe --headless'])


if __name__ == "__main__":
    unittest.main()
