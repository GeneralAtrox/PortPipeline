"""Stage and exercise the real B2 units with a synthetic, non-musical PCM fixture."""
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

GC = Path(__file__).resolve().parents[1]
BASE = GC.parents[1] / "port/base"
sys.path[:0] = [str(GC / "port/tools"), str(BASE.parent / "tools")]
import gc_musyx_slot as slot
from gc_native_c import NativeC


@unittest.skipUnless(sys.platform == "win32", "MSVC x64")
class MusyxB2(unittest.TestCase):
    def test_both_modes(self):
        for hires in (False, True):
            with self.subTest(hires=hires), tempfile.TemporaryDirectory() as tmp:
                self.exercise(Path(tmp), hires)

    @unittest.skipUnless(os.getenv("B2_MUSYX_REFERENCE"), "private B2 verified.c")
    def test_verified_source(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.exercise(Path(tmp), False, Path(os.environ["B2_MUSYX_REFERENCE"]))

    def exercise(self, game, hires, reference=None):
        import build_native
        (game / "game.json").write_text('{"id":"GEAE8P","musyx":"run"}')
        if os.getenv("B2_DOL"):
            dol = Path(os.environ["B2_DOL"])
            spec = slot.stage(game, dol, hires)
        else:
            dol = game / "fixture"
            dol.write_bytes(b"test")
            with patch.object(slot, "identify", return_value=slot.B2["pc"]), \
                 patch.dict(slot.B2, sha256=hashlib.sha256(dol.read_bytes()).hexdigest()):
                spec = slot.stage(game, dol, hires)
        (game / "native_c/manifest.json").write_text(json.dumps(spec))
        active = NativeC(game, "on", "GEAE8P", dol)
        self.assertEqual(active.hook_count + active.patch_count, 0)
        self.assertEqual(NativeC(game, "off", "GEAE8P", dol).functions, {})
        runtime = GC / "port/runtime"
        units = active.units(game, runtime, {})
        self.assertEqual("GC_B2_PCM" in (game / "gc_native_c.h").read_text(), hires)
        header = struct.pack("<8s5I", b"SOALHRA1", 1, 1, 1, 1, 0)
        row = struct.pack("<12s4H2I", b"m1", 74, 0, 5000, 0, 0, 14)
        (game / "samples.bin").write_bytes(header + row + struct.pack("<14h", *([20000, -20000] * 7)))
        exe = game / "sample.exe"
        args = ["/nologo", "/O2", "/W4", "/WX", "/Gy", "/std:c11", "/utf-8",
                "/Fo" + str(game) + "/", "/Fe" + str(exe)]
        args += ["/I" + str(p) for p in (game, GC / "runtime", runtime, BASE)]
        if reference:
            expected = "f269e66ced028b1f43edb3e6c05302bbaf42698eebc861e0b3a3507831d2bc51"
            self.assertEqual(hashlib.sha256(reference.read_bytes()).hexdigest(), expected)
            (game / "gc_types.h").write_text('#include "tc_rt.h"\n')
            args += ["/DB2_REFERENCE", "/I" + str(reference.parent)]
        args += [*map(str, units), str(GC / "tests/test_musyx_b2.c")]
        ok, log = build_native.cl_step(build_native.vcvars64(32 if reference else 64), "sample", args, game, 90,
                                       ["/link", "/OPT:REF", "/WX"])
        self.assertTrue(ok, "\n".join(log))
        run = subprocess.run([exe], cwd=game, timeout=30, capture_output=True, text=True,
                             creationflags=subprocess.CREATE_NO_WINDOW)
        self.assertEqual(run.returncode, 0, run.stderr)
        print(run.stdout.strip())
