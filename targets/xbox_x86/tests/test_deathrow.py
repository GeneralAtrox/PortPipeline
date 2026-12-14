"""Build a synthetic roster against the real Xbox hooks, add-on registry and seat API."""
import sys
import subprocess
import tempfile
import unittest
from pathlib import Path

TARGET = Path(__file__).resolve().parents[1]
BASE = TARGET.parents[1] / "port/base"
KIT = TARGET / "port"


class DeathrowTests(unittest.TestCase):
    def test_release_selection(self):
        sys.path.insert(0, str(KIT / "tools"))
        try:
            from xbp_bundled import bundle
        finally:
            sys.path.pop(0)
        release = "7c201e72ebf28a6cf05d28e3e7355cdf290ffb6cb4e54727df81d06da838933c"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for digest in (None, "0" * 64, release, release[:-1] + "0"):
                unit, _ = bundle(KIT / "addons", digest, root, root)
                self.assertEqual("port_addon_register(&deathrow_8p)" in unit.read_text(), digest == release)
                self.assertEqual("port_addon_register(&deathrow_sprint)" in unit.read_text(), digest == release)
                for name in ("desktop", "tools", "prompts", "online_view"):
                    call = f"port_addon_register(&deathrow_{name})"
                    self.assertEqual(call in unit.read_text(), digest == release)
                    if digest == release:
                        self.assertGreater(unit.read_text().index(call), unit.read_text().index("&deathrow_sprint"))

    @unittest.skipUnless(sys.platform == "win32", "Xbox port uses MSVC")
    def test_seats_and_toggle(self):
        sys.path.insert(0, str(BASE.parent / "tools"))
        try:
            import build_native
        finally:
            sys.path.pop(0)
        with tempfile.TemporaryDirectory(prefix="xbp_8p_") as tmp:
            exe = Path(tmp) / "seats.exe"
            flags = ["/nologo", "/W4", "/WX", "/std:c11", "/O1", "/utf-8", "/DXBP_PORT",
                     "/DWIN32_LEAN_AND_MEAN", "/DNOMINMAX", "/Fe" + str(exe)]
            flags += ["/I" + str(p) for p in (KIT / "runtime", TARGET / "runtime", BASE)]
            flags += [str(p) for p in (TARGET / "tests/test_deathrow.c", KIT / "runtime/xbp_hook.c",
                                       BASE / "port_addon.c", BASE / "seat.c")]
            ok, lines = build_native.cl_step(build_native.vcvars64(), "seats", flags, Path(tmp), 90)
            self.assertTrue(ok, "\n".join(lines))
            run = subprocess.run([str(exe)], cwd=tmp, capture_output=True, text=True, timeout=10,
                                 creationflags=subprocess.CREATE_NO_WINDOW)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
