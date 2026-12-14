"""Exercise a built Saturn kit without opening a window or reading real input.

Set SATURN_TEST_EXE to a port executable. For the playback checks also set
SATURN_TEST_BOOT to a JSON array of the title's --disc, --image and optional
--entry-sr arguments. Runtime outputs go into a fresh temporary directory.
Nearest existing: test_sat_gpu_oracle.py exercises chip rendering without the
base's command line, windowless presentation, registry, or settings file.
"""
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

EXE = os.environ.get("SATURN_TEST_EXE")
BOOT = os.environ.get("SATURN_TEST_BOOT")


@unittest.skipUnless(EXE, "set SATURN_TEST_EXE to a built Saturn game")
class DisplayTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.out = Path(temp.name)

    def invoke(self, *options, code=0):
        args = [EXE, "--no-window", "--no-dialog", "--audio", "off", "--live-input", "off",
                "--record", "off", "--data-directory", str(self.out), "--log", "check.log", *options]
        result = subprocess.run(args, cwd=self.out, capture_output=True, text=True, errors="replace", timeout=40)
        self.assertEqual(result.returncode, code, result.stderr[-1000:])
        return result.stdout

    def test_inventory(self):
        listing = self.invoke("--headless", "--list-addons")
        for name in ("saturn_display", "saturn_resolution"):
            self.assertIn(name + " | ", listing)
        self.assertFalse((self.out / "check.log").exists())

    def test_presets_and_custom(self):
        for aspect in ("auto", "4:3", "16:9", "16:10", "21:9", "32:9", "2.39:1"):
            self.invoke("--headless", "--aspect", aspect, "--list-addons")
        for size in ("auto", "1x", "2x", "3x", "4x", "1920x1080", "2560x1440", "1357x791"):
            self.invoke("--headless", "--internal-res", size, "--output-res", size, "--list-addons")

    def test_invalid(self):
        for key, values in {"--aspect": ["0:3", "16:0", "nan", "16:9x"],
                            "--internal-res": ["5x", "-1x100", "0x0", "1920x1080x", "999999999999x480"],
                            "--output-res": ["12x12", "2560x16385"], "--scaling": ["stretch"],
                            "--addon": ["no_such_addon", "saturn_display=abc"], "--addons": ["maybe"]}.items():
            for value in values:
                with self.subTest(key=key, value=value):
                    self.invoke("--headless", key, value, "--list-addons", code=2)

    def boot(self, *args):
        if not BOOT:
            self.skipTest("set SATURN_TEST_BOOT to a JSON array of boot arguments")
        self.invoke(*json.loads(BOOT), "--stop-at", "50", "--shot", "45", "shot.png", *args)
        log = (self.out / "check.log").read_text(errors="replace")
        self.assertIn("stubs hit: 0 ", log)
        self.assertIn("fallbacks: 0 address(es), 0 entries, 0 instructions interpreted, 0 fault(s)", log)
        return log

    def test_forced_off(self):
        for gate in [("--addons", "off"), ("--headless",), ("--fixed-clock", "1")]:
            with self.subTest(gate=gate):
                log = self.boot(*gate, "--addon", "saturn_display=on", "--internal-res", "4x", "--aspect", "32:9")
                self.assertIn("active 00000000, display 0, resolution 0", log)
                self.assertNotIn("display: internal picture", log)

    def test_saved_and_cli(self):
        (self.out / "settings.txt").write_text(
            "aspect=16:10\ninternal-res=3x\noutput-res=1280x800\nscaling=integer\naddon.saturn_resolution=off\n")
        log = self.boot()
        self.assertIn("saturn_resolution = off (settings)", log)
        log = self.boot("--internal-res", "1920x1080", "--aspect", "16:9", "--scaling", "sharp-bilinear")
        self.assertIn("active 00000003", log)
        self.assertIn("output 1280x800, frame 1280x720", log)
        self.assertIn("output 1280x800, sharp-bilinear", log)
        self.assertEqual(struct.unpack(">II", (self.out / "shot.png").read_bytes()[16:24]), (1280, 800))

    def test_menu(self):
        self.boot("--menu-pick", "3:Display>Aspect ratio>32:9", "--menu-pick", "4:Display>Internal resolution>3x",
                  "--menu-pick", "5:Display>Scaling>integer", "--menu-pick", "6:Display>Output resolution (next start)>2560x1440")
        saved = (self.out / "settings.txt").read_text().replace(" ", "")
        for value in ("aspect=32:9", "internal-res=3x", "output-res=2560x1440", "scaling=integer",
                      "addon.saturn_display=on", "addon.saturn_resolution=on"):
            self.assertIn(value, saved)
        log = self.boot()
        self.assertIn("active 00000003", log)
        self.assertIn("output 2560x1440, frame 2560x720", log)
        self.assertIn("output 2560x1440, integer", log)


if __name__ == "__main__":
    unittest.main()
