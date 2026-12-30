"""Compile and run isolated Xbox runtime fixtures."""

import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TARGET = Path(__file__).resolve().parents[1]
PORT = TARGET.parents[1] / "port"


@unittest.skipUnless(sys.platform == "win32", "Requires Windows and MSVC")
class RuntimeTests(unittest.TestCase):
    def test_draw_diet(self):
        self.run_fixture("test_draw_diet.c", "d3d11.lib", "dxguid.lib")

    def test_room_identity(self):
        self.run_fixture("test_room_identity.c", "bcrypt.lib")

    def test_spatial_audio(self):
        self.run_fixture("test_spatial_audio.c")

    def test_starved_worker(self):
        self.run_fixture("test_thread.c")

    def test_rewind(self):
        self.run_fixture("test_rewind.c")

    def run_fixture(self, source, *libs):
        sys.path.insert(0, str(PORT / "tools"))
        try:
            import build_native
        finally:
            sys.path.pop(0)
        with tempfile.TemporaryDirectory(prefix="xbp_runtime_") as tmp:
            exe = Path(tmp) / "fixture.exe"
            (Path(tmp) / "xbp_native_c.h").write_text("/* No native functions. */\n", encoding="ascii")
            flags = ["/I" + tmp, "/nologo", "/W4", "/WX", "/Gy", "/O2", "/std:c11", "/fp:strict", "/utf-8", "/DXBP_PORT",
                     "/DWIN32_LEAN_AND_MEAN", "/DNOMINMAX", "/Fo" + tmp + "/", "/Fe" + str(exe)]
            flags += ["/I" + str(p) for p in (TARGET / "port/runtime", TARGET / "runtime", PORT / "base")]
            flags.extend(libs)
            flags.append(str(TARGET / "tests" / source))
            ok, lines = build_native.cl_step(build_native.vcvars64(64), "threads", flags, Path(tmp), 90,
                                             ["/link", "/OPT:REF", "/WX"])
            self.assertTrue(ok, "\n".join(lines))
            for toggle in ("0", "1") if source == "test_draw_diet.c" else (None,):
                env = dict(os.environ, XBP_WW_COALESCE=toggle) if toggle else None
                subprocess.run([str(exe)], cwd=tmp, env=env, check=True, timeout=10, creationflags=subprocess.CREATE_NO_WINDOW)
