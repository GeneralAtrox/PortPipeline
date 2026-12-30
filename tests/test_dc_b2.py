"""Set B2_DC_INPUT to the B2 verifier directory for retail SH-4 differentials."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "port/tools"))
import dc_sdk_pack as pack
from dc_native_c import NativeC


class B2(unittest.TestCase):
    def test_abi(self):
        functions = {"8c010000": "dc_display_stop", "8c020000": "dc_sofdec_quad"}
        entries = {}
        pack.bind_prototypes(entries, SimpleNamespace(functions=functions))
        self.assertEqual(entries["8c020000"]["proto"], "u32 sofdecMovieQuad(u32 quad, s32 stretch)")
        for symbol in functions.values():
            file = pack.BODIES / (symbol[3:] + ".c")
            self.assertTrue(pack.definition(file.read_text(), symbol))

    @unittest.skipUnless(os.getenv("B2_DC_INPUT") and sys.platform == "win32", "private B2 images and MSVC")
    def test_retail(self):
        import build_native
        previous, search = sys.dont_write_bytecode, sys.path.copy()
        sys.dont_write_bytecode = True
        sys.path.insert(0, os.environ["B2_DC_INPUT"])
        try:
            from dc_cases import Retail
        finally:
            sys.path[:] = search
            sys.dont_write_bytecode = previous
        dc = ROOT / "targets/dreamcast_sh4"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            vectors = []
            for game, pc, key, length in (("speeddevils", "8c0d7300", "display_stop", 92),
                                          ("gigawing", "8c1350a0", "display_stop", 92),
                                          ("dynamitecop", "8c0d4478", "sofdec_quad", 498)):
                image = pack.exact.matcher().xmatch.Image
                img = image.__new__(image)
                img.functions = {pc: {"bytes": length}}
                img.data = Retail(game).data
                digest = hashlib.sha256(img.data).hexdigest()
                rows = pack.scan(img, {})
                dest = root / game
                pack.materialize(dest, rows, [key], set(), digest, None, [])
                native = NativeC(dict(dir=root, sdk=[], boot_sha256=[digest]), "on", dest / "manifest.json")
                entries = {}
                pack.bind_prototypes(entries, native)
                self.assertEqual(native.wire({}, {}, entries, set())[0], {pc: "dc_" + key})
                if key == "sofdec_quad":
                    img.data = bytearray(img.data)
                    img.data[int(pc, 16) - 0x8c010000 + 520] ^= 1
                    self.assertFalse(pack.scan(img, {}))
                    img.data[int(pc, 16) - 0x8c010000 + 520] ^= 1
                vectors.append((game, key, pc, img.data))
            for game, key, pc, data in vectors:
                movie = key == "sofdec_quad"
                stop = root / ("speeddevils" if movie else game)
                self.compare(build_native, dc, root, stop, game, "quad" if movie else "stop", pc, data)

    def compare(self, build, dc, root, stop, game, kind, pc, data):
        exe = root / "oracle.exe"
        args = ["/nologo", "/O2", "/W4", "/WX", "/fp:strict", "/std:c11", "/utf-8",
                "/Fo" + str(root) + "/", "/Fe" + str(exe)]
        args += ["/I" + str(p) for p in (stop, root / "dynamitecop", ROOT / "port/sdk",
                                         ROOT / "port/runtime", dc / "runtime", dc / "xemu")]
        args += [str(dc / f"xemu/xe_{name}.c") for name in ("int", "mac", "fpu")]
        args.append(str(ROOT / "tests/test_dc_b2.c"))
        ok, log = build.cl_step(build.vcvars64(32), "b2", args, root, 90)
        self.assertTrue(ok, "\n".join(log))
        run = subprocess.run([exe, kind, pc], cwd=root, input=data, capture_output=True,
                             timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
        self.assertEqual(run.returncode, 0, run.stderr.decode(errors="replace"))
        print(game, run.stdout.decode().strip())
