"""Saturn generator, native package and MSVC dispatch tests.
Nearest existing: test_tier0.py checks the common schema, without any SH-2 code.
Run under vcvars32.bat for the linked test. No game assets or full kit build.
"""
import contextlib
import hashlib
import io
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
KIT = ROOT / "port/saturn"
sys.path.insert(0, str(ROOT / "port/tools"))
sys.path.insert(0, str(HERE))
import build_saturn
import gen_saturn
import native_c_manifest as common
import nativise
import sat_native_c as native

C_UNITS = ["sat_call", "sat_call_feat", "sat_state", "sat_main", "sat_net_step", "console_sat",
           "sat_sys", "sat_net_setup", "sat_vdp", "sat_wide", "sat_scsp", "sat_v1g", "sat_v2g", "sat_v2p"]
SOURCE = """#include "sat.h"
int inits, resets;
void fixture_init(void) { ++inits; }
void fixture_reset(void) { ++resets; }
u32 native_flat(u32 a, u32 b, u32 c, u32 d) { return BONUS+a+b+c+d; }
u32 native_overlay(u32 a, u32 b, u32 c, u32 d) { return 2*BONUS+a+b+c+d; }
"""
TX = """u32 fn_ADDR(u32 a0, u32 a1, u32 a2, u32 a3)
{
    return a0+a1+a2+a3;
}
"""
CALLER = """u32 fn_06000020(u32 a0, u32 a1, u32 a2, u32 a3)
{
    TcArgs a = {{a0,a1,a2,a3}};
    u32 r15 = 0x060fe000u;
    return tc_call(0x06000000u, &a);
}
"""


class Saturn(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.game = self.root / "game.json"
        self.pkg = self.root / "native_c"
        self.tx, self.ovl = self.root / "tx", self.root / "ovl"
        for d in (self.pkg, self.tx, self.ovl):
            d.mkdir()
        self.path = self.pkg / "manifest.json"
        self.src = self.pkg / "funcs.c"
        self.src.write_text(SOURCE)
        self.boot = self.root / "image.bin"
        self.boot.write_bytes(b"\x11" * 128)
        self.overlay = self.root / "overlay.bin"
        self.overlay.write_bytes(b"\x11" * 16 + b"\x22" * 48)
        self.cfg = dict(image_base="0x06000000", image="image.bin", entry="0x06000020", entry_sp="0x060ff000")
        self.game.write_text(json.dumps(dict(saturn=self.cfg)))
        for folder, addr in ((self.tx, "06000000"), (self.tx, "06000040"), (self.ovl, "06000040"), (self.ovl, "06000060")):
            text = TX.replace("ADDR", addr)
            if addr == "06000000":
                text = text.replace("return", "u32 r15 = 0x060fe000u; r15 -= 16u; (void)r15; return")
            (folder / f"{addr}.c").write_text(text)
        (self.tx / "06000020.c").write_text(CALLER)
        self.boot_hash = hashlib.sha256(self.boot.read_bytes()).hexdigest()
        img = (0x06000040, self.overlay.read_bytes())
        self.spec = dict(sha256=native.image_digest(self.boot_hash, [("A", img)]), sources=["funcs.c"],
                         defines={"BONUS": 100}, on_init="fixture_init", on_reset="fixture_reset",
                         functions={"0x06000000": dict(symbol="native_flat", tier="master:awake"),
                                    "06000040@A": dict(symbol="native_overlay", tier="both:awake"),
                                    "06000060@A": dict(symbol="native_overlay", tier="both:resumable")})
        self.write()

    def write(self):
        self.path.write_text(json.dumps(self.spec))

    def generate(self, name="gen", *args):
        out = self.root / name
        params = ["--game", str(self.game), "--tx", str(self.tx), "--out", str(out), "--overlay",
                  f"A={self.ovl}@{self.overlay}@06000040", *args]
        with contextlib.redirect_stdout(io.StringIO()):
            gen_saturn.main(params)
        return out

    def refused(self, reason, *args):
        self.write()
        err = io.StringIO()
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(err):
            self.generate("bad", *args)
        self.assertIn(reason, err.getvalue())

    def test_disabled(self):
        self.path.unlink()
        original = self.generate("auto")
        self.refused("missing", "--native-c-manifest", str(self.root / "missing.json"))
        self.path.write_text("not json")
        off = self.generate("off", "--native-c", "off")
        def files(d):
            return {p.name: p.read_bytes() for p in d.iterdir()}
        self.assertEqual(files(original), files(off))
        self.assertIn("fn_06000000(", (off / "txchunk_00.c").read_text())
        self.assertIn("fn_06000040_A(", (off / "txchunk_01.c").read_text())
        self.assertEqual(native.build_inputs(off, "off", self.path, []), ([], []))
        with self.assertRaisesRegex(ValueError, "regenerate"):
            native.build_inputs(off, "on", None, [])

    def test_hash(self):
        self.boot.write_bytes(b"\xab" * 128)
        self.refused("mismatched sha256")
        self.boot.write_bytes(b"\x11" * 128)
        self.overlay.write_bytes(b"\xff" * 64)
        self.refused("mismatched sha256")
        self.spec.pop("sha256")
        self.refused("missing required sha256")

    def test_ambiguous_overlay(self):
        self.overlay.write_bytes(b"\x11" * 64)
        self.spec["sha256"] = native.image_digest(self.boot_hash, [("A", (0x06000040, self.overlay.read_bytes()))])
        self.refused("indistinguishable")

    def test_switch_in_place(self):
        self.generate()
        out = self.generate("gen", "--native-c", "off")
        self.assertFalse((out / native.META).exists())
        self.assertEqual(native.build_inputs(out, None, None, []), ([], []))
        self.assertIn("fn_06000000(", (out / "txchunk_00.c").read_text())

    def test_labels_and_keys(self):
        entries = self.spec["functions"]
        for tier in ("master", "both", "awake", "master:unknown", 1):
            entries["0x06000000"]["tier"] = tier
            self.refused("CPU and sleeping-task")
        entries["0x06000000"] = "native_flat"
        self.refused("CPU and sleeping-task")
        del entries["0x06000000"]
        entries["06000042@A"] = entries["06000040@A"]
        self.refused("no translation")
        entries["06000040@a"] = entries.pop("06000042@A")
        self.refused("missing overlay")
        entries["06000041"] = entries.pop("06000040@a")
        self.refused("misaligned")

    def test_hooks(self):
        out = self.generate()
        game = self.root / "game.c"
        game.write_text("void start(void) { sat_hook_add(ctx, 0x06000040u, fn); }")
        with self.assertRaisesRegex(ValueError, "collision at 0x06000040"):
            native.build_inputs(out, None, None, [game])
        game.write_text("const SatGameHooks sat_game_table = { .slave_worker = 0x06000000u };")
        with self.assertRaisesRegex(ValueError, "slave worker"):
            native.build_inputs(out, None, None, [game])
        self.game.write_text(json.dumps(dict(saturn=dict(self.cfg, movie={"call": "0x06000000"}))))
        self.refused("collision")
        self.game.write_text(json.dumps(dict(saturn=self.cfg, wrap={"06000000": "bad"})))
        self.refused("collision at 0x06000000")

    def test_build_command(self):
        # Inspect the real command without invoking a full build or vcpkg.
        out = self.generate()
        exe = self.root / "host dir" / "fixture.exe"
        with (mock.patch.object(build_saturn.game_config, "vcvars32", return_value="vcvars32.bat"),
              mock.patch.object(build_saturn.game_config, "toolchain", return_value={}),
              mock.patch.object(build_saturn, "sdl3", return_value=self.root),
              # Simulate vcvars with no LLVM installed so the response lists guest sources.
              mock.patch.object(build_saturn.subprocess, "run", return_value=subprocess.CompletedProcess([], 0, stdout="PATH=")),
              mock.patch.object(build_saturn.shutil, "copy2")):
            self.assertEqual(build_saturn.run(out, exe, False, 1, native_c="on"), 0)
        args = (exe.parent / "obj/sat_native_c.rsp").read_text(encoding="utf-16")
        self.assertEqual(args.count(str(self.src)), 1)
        self.assertIn("/DBONUS=100", args)
        self.assertIn("sat_table.c", args)
        self.assertIn("txchunk_00.c", args)
        self.assertNotIn("txchunk_01.c", args)
        self.assertIn("sat_native_c.rsp", (exe.parent / "build_saturn.bat").read_text())

    def test_flat_only_and_custom_path(self):
        self.spec["functions"] = {"06000000": self.spec["functions"]["0x06000000"]}
        self.spec["sha256"] = self.boot_hash
        self.write()
        other = self.path.rename(self.pkg / "custom.json")
        out = self.generate("flat", "--native-c", "on", "--native-c-manifest", str(other))
        self.assertIn("native_flat", (out / "sat_table.c").read_text())
        self.assertIn("fn_06000040_A", (out / "sat_table.c").read_text())
        self.assertEqual(native.build_inputs(out, "on", other, [])[0], [str(self.src)])
        with self.assertRaisesRegex(ValueError, "regenerate"):
            native.build_inputs(out, "off", None, [])
        self.spec["on_reset"] = "different"
        other.write_text(json.dumps(self.spec))
        with self.assertRaisesRegex(ValueError, "changed"):
            native.build_inputs(out, "on", other, [])

    def test_wiring(self):
        out = self.generate("on", "--native-c", "on", "--nativise", "off")
        self.assertIn(common.digest(self.spec).hex(), (out / "sat_game.h").read_text())
        table = (out / "sat_table.c").read_text()
        self.assertEqual(nativise.call_bindings(table), {0x06000000: 0, 0x06000020: 1, 0x06000060: 4})
        for name in ("fn_06000000", "fn_06000040_A", "fn_06000060_A"):
            self.assertNotIn(name, "".join(f.read_text() for f in out.glob("*.c")))
        counts = nativise.apply(out, self.root / "direct", ("direct_call",))
        self.assertEqual(counts["direct_call"], 1)
        with self.assertRaisesRegex(ValueError, "--nativise off"):  # nativised units are never taken for plain ones
            nativise.apply(self.generate("again"), self.root / "plain", ())

    @unittest.skipUnless(shutil.which("cl"), "use an MSVC developer shell")
    def test_link(self):
        out = self.generate("direct")  # nativised, as a game's build is
        units = [KIT / (n + ".c") for n in C_UNITS]
        cl = ["cl", "/nologo", "/W4", "/WX", "/O2", "/Gy", "/Gw", "/MT", "/DWIN32_LEAN_AND_MEAN", "/DNOMINMAX", "/D_CRT_SECURE_NO_WARNINGS",
              "/I" + str(KIT), "/I" + str(ROOT / "port/base"), "/I" + str(ROOT / "targets/saturn_sh2/runtime")]
        off = self.generate("off", "--native-c", "off")
        subprocess.run([*cl, "/I" + str(off), "/c", *units], cwd=self.root, check=True)
        subprocess.run([*cl, "/I" + str(off), "/DSAT_SOUND_CPU=1", "/DSAT_SOUND_THREAD=1",
                        "/c", KIT / "sat_scsp.c"], cwd=self.root, check=True)
        sources, flags = native.build_inputs(out, "on", None, [])
        args = [*cl, "/I" + str(out), *flags, "/c", *units, *sources, HERE / "test_sat_native_c.c",
                out / "sat_table.c", out / "txextra.c", out / "txchunk_00.c"]
        rsp = self.root / "fixture inputs.rsp"
        rsp.write_text(subprocess.list2cmdline(args[1:]), encoding="utf-16")
        subprocess.run(["cl", "@" + str(rsp)], cwd=self.root, check=True)
        subprocess.run(["link", "/nologo", "/WX", "/OPT:REF", "/OUT:test.exe", "test_sat_native_c.obj",
                        "sat_call.obj", "sat_call_feat.obj", "sat_table.obj",
                        "txchunk_00.obj", "txextra.obj", "funcs.obj"], cwd=self.root, check=True)
        exe = self.root / "test.exe"
        subprocess.run([exe], cwd=self.root, check=True)
        version = subprocess.check_output([exe, "--version"], cwd=self.root, text=True)
        self.assertIn("hook_count: 0\npatch_count: 0", version)
        for mode, msg in [("slave", "master-only"), ("sleep", "missing sleeping-task continuation")]:
            bad = subprocess.run([exe, mode], cwd=self.root, capture_output=True, text=True)
            self.assertEqual(bad.returncode, 1)
            self.assertIn(msg, bad.stderr)


if __name__ == "__main__":
    unittest.main()
