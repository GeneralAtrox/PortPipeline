"""Wave 20 mixed MSVC/LLVM guest builds, hot placement and profile reuse.
Nearest existing: test_xb_wave18.py - tests compiler routing with the MSVC linker.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import xb_build_flags as flags


class Layout(unittest.TestCase):
    def test_options(self):
        ap = argparse.ArgumentParser()
        flags.build_options(ap)
        a = ap.parse_args([])
        self.assertEqual((a.pgo, a.thin_lto, a.pgo_profile), ("off", "off", None))
        self.assertFalse(flags.llvm_build(None, {}).linker)
        with self.assertRaisesRegex(SystemExit, "clang-cl"):
            flags.llvm_build(None, {}, thin="on")
        with self.assertRaisesRegex(SystemExit, "clang-cl"):
            flags.llvm_build(None, {}, "gen")
        with self.assertRaisesRegex(SystemExit, "requires"):
            flags.llvm_build(None, {}, profile=Path("unused"))
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            clang = root / "clang-cl.exe"
            with patch.object(shutil, "which", return_value=None), self.assertRaisesRegex(SystemExit, "lld-link"):
                flags.llvm_build(clang, {}, thin="on")
            (root / "lld-link.exe").touch()
            with self.assertRaisesRegex(SystemExit, "merged"):
                flags.llvm_build(clang, {}, "use")
            with self.assertRaisesRegex(SystemExit, "indexed"):
                flags.llvm_build(clang, {}, "use", root / "lld-link.exe")
            (root / "hot.txt").write_text("83000000\n")
            (root / "hot_functions.txt").write_text("0x8300000A fn_8300000B # samples\n")
            with patch.dict(os.environ, {"XB_GEN_HOT": "1", "XB_HOT_LAYOUT": "1"}):
                hot = flags.hot_list(root)
                self.assertEqual(hot, {"fn_83000000", "fn_8300000a", "fn_8300000b"})
                self.assertNotEqual(flags.runtime_signature([], hot=hot), flags.runtime_signature([]))
                sig = flags.runtime_signature([], hot=hot)
                os.environ["XB_HOT_LAYOUT"] = "0"
                self.assertNotEqual(sig, flags.runtime_signature([], hot=hot))
                os.environ["XB_GEN_HOT"] = "0"
                self.assertFalse(flags.hot_list(root))

    def build(self, root, clang=None, opts=flags.LLVM()):
        gen = root / "gen"
        gen.mkdir(exist_ok=True)
        hot, cold, poll = [gen / f"fn_{p:08x}.c" for p in (0x83000000, 0x83000004, 0x83000008)]
        host = root / "xb_prof.c"
        hot.write_text("__declspec(noinline) int hot(int x) { return x ? x + 1 : 0; }\n")
        cold.write_text("__declspec(noinline) int cold(int x) { return x * 3; }\n")
        poll.write_text("int rd32(int p); void poll(int p) { while(rd32(p)){} }\n")
        host.write_text(HOST)
        exe = root / "check.exe"
        inputs = [hot, cold, poll, host]
        base = ["/nologo", "/c", "/W4", "/WX", "/fp:strict", "/O1", "/MP", f"/Fo{root}\\"]
        groups = flags.compile_groups(base, inputs, set(), {}, {hot.stem}, clang=clang, llvm=opts)
        route = {s: fl for fl, _, files in groups for s in files}
        self.assertFalse(any(f.startswith("/FI") for f in route[cold]))
        self.assertIn("/O1", route[poll])
        self.assertFalse(set(opts.flags) & set(route[poll] + route[host]))
        for cmd in flags.compile_batches(root, "cl", clang, groups):
            subprocess.run(cmd, cwd=root, check=True)
        objs = [root / (s.stem + ".obj") for s in inputs]
        cmd = flags.link_command("cl", opts, exe, objs, ["kernel32.lib"])
        subprocess.run(cmd, cwd=root, check=True)
        subprocess.run([str(exe)], cwd=root, check=True, timeout=10)
        layout = exe.with_suffix(".map").read_text(errors="replace")
        if opts.msvc_link:
            # MSVC PGO reorders code during /USEPROFILE. Check the training output instead.
            if opts.pgort:
                self.assertTrue(list(root.glob("xbox_run!*.pgc")))
        else:
            self.assertIn(".text$hot", layout)
        if "/clang:-flto=thin" in opts.flags:
            self.assertIn(".lto.", layout)
        return flags.runtime_signature([], clang, opts, [hot.stem])

    @unittest.skipUnless(shutil.which("cl"), "requires x64 VS")
    def test_msvc_pgo(self):
        with tempfile.TemporaryDirectory(prefix="msvc pgo ") as tmp:
            root = Path(tmp)
            for mode in ("gen", "use"):
                clang, opts = flags.guest_build("auto", os.environ, root, mode)
                self.assertIsNone(clang)
                self.assertIn("/GL", opts.flags)
                self.assertIn("/LTCG", opts.msvc_link)
                self.build(root, clang, opts)
                self.assertTrue((root / "xbox_run.pgd").is_file())

    @unittest.skipUnless(shutil.which("cl"), "requires x64 VS")
    def test_msvc(self):
        with tempfile.TemporaryDirectory(prefix="hot test ") as tmp, patch.dict(os.environ, {"XB_GEN_HOT": "1", "XB_HOT_LAYOUT": "1"}):
            self.build(Path(tmp))

    @unittest.skipUnless(shutil.which("cl") and shutil.which("llvm-profdata"), "requires x64 VS and LLVM tools")
    def test_profile_roundtrip(self):
        with tempfile.TemporaryDirectory(prefix="pgo test ") as tmp, patch.dict(os.environ, {"XB_GEN_HOT": "1", "XB_HOT_LAYOUT": "1"}):
            os.environ.pop("LLVM_PROFILE_FILE", None)
            root = Path(tmp)
            clang = flags.guest_compiler("clang-cl", os.environ)
            raw, profile = root / "training.profraw", root / "merged.profdata"
            gen = flags.llvm_build(clang, os.environ, "gen", raw, "on")
            self.build(root, clang, flags.llvm_build(clang, os.environ, thin="on"))
            before = self.build(root, clang, gen)
            self.assertTrue(raw.stat().st_size)
            subprocess.run(["llvm-profdata", "merge", raw, "-o", profile], check=True)
            use = flags.llvm_build(clang, os.environ, "use", profile, "on")
            self.build(root, clang, flags.llvm_build(clang, os.environ, "use", profile))
            after = self.build(root, clang, use)
            self.assertNotEqual(before, after)
            subprocess.run(["llvm-profdata", "merge", raw, raw, "-o", profile], check=True)
            again = flags.llvm_build(clang, os.environ, "use", profile, "on")
            self.assertNotEqual(use.digest, again.digest)


HOST = r"""
#include <windows.h>
int hot(int x);
int cold(int x);
int rd32(int p) { return p; }
#ifdef XB_PGO_GEN
extern int __llvm_profile_write_file(void);
#endif
int main(void) {
    if (hot(1) != 2 || cold(3) != 9) return 1;
#ifdef XB_PGO_GEN
    ExitProcess((UINT)__llvm_profile_write_file());
#else
    return 0;
#endif
}
"""

if __name__ == "__main__":
    unittest.main()
