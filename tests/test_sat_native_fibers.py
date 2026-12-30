"""Saturn kit: ASan and the guest contexts' fibers, and native C on overlay rows called by interpreted code.
No game assets or full kit build; both fixtures link the kit's own units under the 32-bit MSVC."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "port/tools"))
import game_config

INCLUDES = ("port/saturn", "port/saturn/tools", "port/base", "targets/saturn_sh2/runtime")
KIT = ROOT / "port/saturn"


class Fixture(unittest.TestCase):
    def setUp(self):
        if not game_config.vcvars32():
            self.skipTest("requires MSVC x86")
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)

    def shell(self, command):
        # vcvars also puts the x86 ASan runtime on the test's PATH
        return subprocess.run(f'cmd /d /s /c ""{game_config.vcvars32()}" >nul && {command}"', cwd=self.dir,
                              capture_output=True, text=True, timeout=300)

    def build(self, name, flags, sources):
        args = subprocess.list2cmdline(
            ["/nologo", "/O2", "/W4", "/WX", "/MT", "/Gy", "/DWIN32_LEAN_AND_MEAN", "/DNOMINMAX", "/D_CRT_SECURE_NO_WARNINGS", "/DTC_ARGS_NO_FR",
             *flags,
             *("/I" + str(ROOT / d) for d in INCLUDES), *map(str, sources), "/Fe" + name, "/link", "/INCREMENTAL:NO", "/OPT:REF"])
        r = self.shell("cl " + args)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)


class Fibers(Fixture):
    def test_left_frames(self):
        source = [ROOT / "tests/test_sat_fibers.c"]
        for name, flags in (("plain.exe", []), ("kit.exe", ["/fsanitize=address", "/Z7"]),
                            ("before.exe", ["/fsanitize=address", "/Z7", "/DWITHOUT_CLEAN"])):
            self.build(name, flags, source)
            for mode in ("longjmp", "recycle"):
                with self.subTest(exe=name, mode=mode):
                    r = self.shell(f".\\{name} {mode}")
                    if name == "before.exe":  # the fault is real: without the kit's clearing the same run is stopped
                        self.assertNotEqual(r.returncode, 0, r.stdout)
                        self.assertIn("AddressSanitizer: stack-buffer-overflow", r.stderr)
                    else:
                        self.assertEqual((r.returncode, r.stdout), (0, "done over=1\n"), r.stderr)
                        self.assertNotIn("ERROR: AddressSanitizer", r.stderr)


class OverlayNative(Fixture):
    def test_charges(self):
        self.build("ovl.exe", ["/DSAT_NATIVE_COUNT=2", "/DSAT_HOOK_COUNT=0", "/DSAT_PATCH_COUNT=0"],
                   [ROOT / "tests/test_sat_ovl_native.c", KIT / "sat_call.c", KIT / "sat_interp.c"])
        r = self.shell(".\\ovl.exe")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertTrue(r.stdout.endswith("passed\n"), r.stdout)


if __name__ == "__main__":
    unittest.main()
