"""Release compiler selection, including fallback when VS does not install LLVM."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "port/tools"),
                *(str(ROOT / "targets" / t / "port/tools") for t in ("gamecube_ppc", "xbox_x86", "xbox360_ppc"))]
from core import toolcfg
import build_saturn
import gc_build
import xb_build_flags
import xbp_compile


class GuestCompiler(unittest.TestCase):
    def test_shared_profile_defaults(self):
        import argparse
        import guest_llvm
        self.assertIs(guest_llvm.llvm_build, xb_build_flags.llvm_build)
        for msvc in (False, True):
            ap = argparse.ArgumentParser()
            guest_llvm.build_options(ap, msvc=msvc)
            args = ap.parse_args([])
            self.assertEqual((args.pgo, args.thin_lto, args.pgo_profile), ("off", "off", None))
            self.assertEqual(guest_llvm.llvm_build(None, {}), guest_llvm.LLVM())
        with tempfile.TemporaryDirectory() as tmp, patch.dict(os.environ, {"XB_GEN_HOT": "0"}):
            root = Path(tmp)
            (root / "hot.txt").write_text("80001000")
            self.assertFalse(guest_llvm.hot_list(root))
            self.assertEqual(guest_llvm.hot_list(root, xbox=False), {"fn_80001000"})

    def test_auto(self):
        with tempfile.TemporaryDirectory() as tmp, patch.dict(os.environ, {"XB_CHECK_UNITS": "0", "XB_GEN_OPT": ""}):
            root = Path(tmp)
            env = {"Path": str(root), "VCInstallDir": str(root)}
            self.check_auto(env, None)
            for parent in ("Tools/Llvm/bin", "Tools/Llvm/x64/bin", "."):
                exe = root / parent / "clang-cl.exe"
                exe.parent.mkdir(parents=True, exist_ok=True)
                exe.touch(mode=0o755)
                self.check_auto(env, str(exe))

    def check_auto(self, env, clang):
        self.assertEqual(toolcfg.guest_clang(env), clang)
        self.assertEqual(gc_build.guest_tool("auto", "release", env, "cl"), clang or "cl")
        self.assertEqual(gc_build.guest_tool(None, "release", env, "cl"), clang or "cl")
        self.assertEqual(xbp_compile.guest_compiler("auto", env), clang)
        self.assertEqual(xb_build_flags.guest_compiler("auto", env), clang)
        output = "\n".join(f"{k}={v}" for k, v in env.items())
        with patch.object(subprocess, "run", return_value=subprocess.CompletedProcess([], 0, output)):
            selected = build_saturn.guest_clang("auto", False)
            self.assertEqual(selected and selected[0], clang)

    def test_diagnostics(self):
        with patch.object(toolcfg, "guest_clang", side_effect=AssertionError("unexpected lookup")):
            for variant in ("asan", "checked", "o1", "pgo"):
                self.assertEqual(gc_build.guest_tool("auto", variant, {}, "cl"), "cl")
            self.assertEqual(gc_build.guest_tool("msvc", "release", {}, "cl"), "cl")
            self.assertIsNone(build_saturn.guest_clang("msvc", False))
            self.assertIsNone(build_saturn.guest_clang("auto", True))
            self.assertIsNone(xbp_compile.guest_compiler("msvc", {}))
            self.assertIsNone(xbp_compile.guest_compiler("auto", {}, checked=True))
            self.assertIsNone(xb_build_flags.guest_compiler("msvc", {}))
            self.assertIsNone(xb_build_flags.guest_compiler("auto", {}, "gen"))
            for key, value in (("XB_CHECK_UNITS", "1"), ("XB_GEN_OPT", "/O1")):
                with patch.dict(os.environ, {key: value}):
                    self.assertIsNone(xb_build_flags.guest_compiler("auto", {}))

    @unittest.skipUnless(shutil.which("cmake") and shutil.which("ninja"), "requires CMake and Ninja")
    def test_dreamcast(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            compiler = root / "clang-cl.exe"
            compiler.touch(mode=0o755)
            cmake = ROOT / "port/guest_compiler.cmake"
            (root / "CMakeLists.txt").write_text(f"""cmake_minimum_required(VERSION 3.20)
project(Guest NONE)
option(PORT_GAME_O2 "optimized" ON)
set(PORT_TX "{root.as_posix()}/unit.c")
set(PORT_C_BASE /fp:strict)
set(PORT_GAME_OPT /O2)
include("{cmake.as_posix()}")
add_custom_target(guest DEPENDS "${{PORT_TX}}")
file(WRITE "${{CMAKE_BINARY_DIR}}/selection" "${{PORT_TX}}")
""")
            (root / "unit.c").touch()
            for i, option in enumerate(("", "PORT_ASAN=ON", "PORT_CHECKED=ON", "PORT_GAME_O2=OFF",
                                        "PORT_PGO=ON", "PORT_GUEST_COMPILER=msvc", None)):
                out = root / str(i)
                cmd = ["cmake", "-G", "Ninja", "-S", root, "-B", out]
                if option:
                    cmd.append("-D" + option)
                if option is None:
                    cmd.extend(["-DCMAKE_FIND_USE_SYSTEM_ENVIRONMENT_PATH=OFF", "-DCMAKE_FIND_USE_CMAKE_SYSTEM_PATH=OFF",
                                "-DCMAKE_MAKE_PROGRAM=" + shutil.which("ninja")])
                else:
                    cmd.append("-DPORT_CLANG_CL=" + str(compiler))
                with patch.dict(os.environ, {"VCINSTALLDIR": "", "PORT_GUEST_COMPILER": ""}):
                    subprocess.run(cmd, check=True, capture_output=True, timeout=30)
                selected = (out / "selection").read_text()
                self.assertEqual(selected.endswith(".obj"), i == 0)
                if not i:
                    ninja = (out / "build.ninja").read_text()
                    for flag in ("/O2", "/fp:strict", "-ffp-contract=off"):
                        self.assertIn(flag, ninja)
