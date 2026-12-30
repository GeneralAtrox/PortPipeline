"""MSVC x64 Xbox SDK proofs. Set XBP_MATH_PORT to a translated recomp
directory to also compare against that title's actual D3DX translations."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

X = Path(__file__).resolve().parents[1]
BASE = X.parents[1] / "port/base"
sys.path[:0] = [str(X / "port/tools"), str(BASE.parent / "tools")]
import xbp_math_profile as profile
import xbp_native_lib as lib


def translated(port):
    info = json.loads((port / "ws/image.json").read_text())
    image = (port / "ws/image.bin").read_bytes()
    result = {}
    for row in lib.rows(port / "lib/xdk_functions.tsv"):
        addr = row["addr"]
        for tag, name in [("MUL", "mat4_mul"), ("QUAT", "mat4_from_quat")]:
            routine = profile.ROUTINES["xbox.d3dx." + name]
            if row["length"] not in {b["length"] for b in routine["bodies"].values()}:
                continue
            if tag in result or not profile.is_body(routine, image, info, addr):
                continue
            path = port / f"build/tx/c/{addr:08x}.c"
            if not path.is_file():
                continue
            result[tag] = [f"/DTX_{tag}=xb_fn_{addr:08x}", str(path)]
            if tag == "QUAT":
                offset = addr - info["base"] + 11
                constant = int.from_bytes(image[offset:offset+4], "little")
                result[tag].append(f"/DTX_TWO={constant}")
    return result["MUL"] + result["QUAT"]


@unittest.skipUnless(sys.platform == "win32", "MSVC x64")
class Differential(unittest.TestCase):
    def run_c(self, name, flags=()):
        import build_native
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            exe = root / "math.exe"
            args = ["/nologo", "/W4", "/WX", "/O2", "/Gy", "/std:c11", "/fp:strict", "/utf-8", "/DXBP_PORT",
                    "/Fo" + directory + "/", "/Fe" + str(exe)]
            args += ["/I" + str(p) for p in (X / "runtime", X / "port/runtime", BASE)]
            args += [f for f in flags if f.startswith("/D")]
            if name == "test_inline_x87.c":
                args.append(str(X / "port/runtime/xbp_x87_wide.c"))
            args += [str(p) for p in sorted((X / "runtime").glob("xb_x87*.c"))]
            if name == "test_native_math.c":
                args += [str(X / "port/runtime/xbp_math.c"), str(BASE / "port_math.c")]
            args += [str(X / "tests" / name)] + [f for f in flags if not f.startswith("/D")]
            ok, lines = build_native.cl_step(build_native.vcvars64(64), "math", args, root, 90,
                                             ["/link", "/OPT:REF", "/WX"])
            self.assertTrue(ok, "\n".join(lines))
            run = subprocess.run([exe], cwd=root, timeout=150, capture_output=True, text=True,
                                 creationflags=subprocess.CREATE_NO_WINDOW)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            print(run.stdout, end="")

    def test_inline_x87(self):
        self.run_c("test_inline_x87.c")

    def test_fsincos(self):
        self.run_c("test_fsincos.c")

    def test_native_math(self):
        path = os.getenv("XBP_MATH_PORT")
        self.run_c("test_native_math.c", translated(Path(path)) if path else ())
