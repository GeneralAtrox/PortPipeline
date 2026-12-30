"""Count registration attempts, including calls removed before the first frame."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

X = Path(__file__).resolve().parents[1]
BASE = X.parents[1] / "port/base"
sys.path[:0] = [str(X / "port/tools"), str(BASE.parent / "tools")]
import xbp_native_c


@unittest.skipUnless(sys.platform == "win32", "MSVC x64")
class Startup(unittest.TestCase):
    def test_startup(self):
        import build_native
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            pkg = root / "native_c"
            pkg.mkdir()
            (pkg / "view.c").write_text("void view(void) {}\n")
            for mode, pc, expected in (("on", "000390f0", 0), (None, "000381b0", 0), ("off", "000381b0", 1)):
                (pkg / "manifest.json").write_text(json.dumps({"functions": {pc: "view"}}))
                native = xbp_native_c.NativeC(root, mode, "test", "1" * 64)
                native.units(root, [], {})
                exe = root / "start.exe"
                args = ["/nologo", "/W4", "/WX", "/O2", "/std:c11", "/utf-8", "/DXBP_PORT",
                        "/Fo" + directory + "/", "/Fe" + str(exe)]
                args += ["/I" + str(p) for p in (root, X / "runtime", X / "port/runtime", BASE)]
                args.append(str(X / "tests/test_wide_start.c"))
                ok, log = build_native.cl_step(build_native.vcvars64(64), "start", args, root, 90)
                self.assertTrue(ok, "\n".join(log))
                subprocess.run([exe, str(expected)], cwd=root, timeout=10, check=True,
                               creationflags=subprocess.CREATE_NO_WINDOW)
