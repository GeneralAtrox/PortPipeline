"""Tests of the Mega Drive's native C packages: manifest rules, code generation, and a linked fixture cartridge.

Run from an x64 MSVC prompt (the compiled half is skipped without cl):  py -3.12 tests/test_native_c.py

Nearest existing: tools/merge_rules/test_tier0.py - the shared schema only, no cartridge, clocks or dispatch.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
KIT = HERE.parent
sys.path[:0] = [str(KIT)]
import gen_native_c as native_c  # noqa: E402

SUM, FILL = 0x400, 0x480
SUM_CYCLES = 4 + 12 + 8 + 32*(8 + 12) + 31*10 + 14 + 16 + 16    # the 68000 manual's figures


def cartridge():
    """Main loop, a V and an H interrupt handler that log where and when they landed, and two routines."""
    rom = bytearray(b"\xff" * 0x2000)

    def put(at, *words):
        rom[at:at+2*len(words)] = struct.pack(f">{len(words)}H", *words)
        return at + 2*len(words)

    for vector in range(64):
        put(vector*4, 0, 0x3f0)
    put(0, 0x00ff, 0xfe00, 0, 0x200)
    put(28*4, 0, 0x380)                                     # level 4, horizontal
    put(30*4, 0, 0x300)                                     # level 6, vertical
    rom[0x100:0x200] = b" " * 256
    at = put(0x200, 0x46fc, 0x2700, 0x41f9, 0x00c0, 0x0004)  # mask, lea VDP control,a0
    for reg in (0x8014, 0x8174, 0x8230, 0x8407, 0x8578, 0x8700, 0x8a28, 0x8b00, 0x8c81, 0x8d3f, 0x8f02, 0x9001):
        at = put(at, 0x30bc, reg)                           # move.w #reg,(a0): H40, both interrupts, 64x32 planes
    assert at <= 0x240
    at = put(at, *[0x4e71] * ((0x240 - at)//2))
    at = put(at, 0x4df9, 0x00ff, 0x2000, 0x4bf9, 0x00ff, 0x6000, 0x7e00)  # lea logs,a6/a5, moveq #0,d7
    # Colours 1 and 2, one solid tile in the plane, one sprite.
    at = put(at, 0x20bc, 0xc002, 0x0000, 0x317c, 0x0eee, 0xfffc)          # CRAM 2
    at = put(at, 0x20bc, 0x4020, 0x0000, 0x343c, 15, 0x317c, 0x1010, 0xfffc, 0x51ca, 0xfff8)  # tile 1
    at = put(at, 0x20bc, 0x4082, 0x0003, 0x343c, 40, 0x317c, 0x0001, 0xfffc, 0x51ca, 0xfff8)  # plane A row 1
    at = put(at, 0x46fc, 0x2300)
    main = at
    at = put(at, 0x4eb9, 0, SUM)                            # jsr sum_words
    at = put(at, 0x45f9, 0x00ff, 0x3000, 0x3607, 0x0243, 63, 0x3407)      # a2, d3 = d7 & 63, d2 = d7
    at = put(at, 0x4eb9, 0, FILL)                           # jsr fill_words
    at = put(at, 0x5247, 0x52b9, 0x00ff, 0x0000)            # addq d7, addq.l the pass count
    at = put(at, 0x6000, (main - at - 2) & 0xffff)
    assert at <= 0x300
    # Vertical: scroll plane A and move the sprite with it, then log the H/V counter and the interrupted PC.
    at = put(0x300, 0x2f00, 0x5279, 0x00ff, 0x0020)         # move.l d0,-(sp), addq.w #1,scroll
    at = put(at, 0x20bc, 0x7c00, 0x0003, 0x3179, 0x00ff, 0x0020, 0xfffc)  # hscroll table entry
    at = put(at, 0x20bc, 0x7000, 0x0003, 0x317c, 0x00a0, 0xfffc, 0x317c, 0, 0xfffc, 0x317c, 1, 0xfffc)
    at = put(at, 0x3039, 0x00ff, 0x0020, 0x0640, 0x00a0, 0x3140, 0xfffc)  # x = scroll + 160
    at = put(at, 0x3cf9, 0x00c0, 0x0008, 0x2cef, 6, 0x201f, 0x4e73)       # (a6)+ = HV, PC, then rte
    assert at <= 0x380
    put(0x380, 0x3af9, 0x00c0, 0x0008, 0x2aef, 2,           # (a5)+ = HV, PC
        0xbbfc, 0x00ff, 0xf000, 0x6506, 0x4bf9, 0x00ff, 0x6000, 0x4e73)   # wrap the log
    put(0x3f0, 0x60fe)
    at = put(SUM, 0x7000, 0x43f9, 0x00ff, 0x1000, 0x323c, 31)
    at = put(at, 0xd051, 0x5259, 0x51c9, 0xfffa, 0x33c0, 0x00ff, 0x0010, 0x4e75)
    sum_end = at
    at = put(FILL, 0x34c2, 0x51cb, 0xfffc, 0x4e75)
    return bytes(rom), sum_end - SUM, at - FILL


ROM, SUM_BYTES, FILL_BYTES = cartridge()


def manifest(**change):
    spec = {
        "sha256": hashlib.sha256(ROM).hexdigest(),
        "functions": {f"{SUM:x}": "sum_words", f"0x{FILL:x}": "fill_words"},
        "sources": ["native_routines.c"], "on_init": "fixture_init", "on_reset": "fixture_reset",
        "defines": {"sum_words_BYTES": SUM_BYTES, "sum_words_CYCLES": SUM_CYCLES, "fill_words_BYTES": FILL_BYTES,
                    "fill_words_CYCLES_MIN": 8 + 14 + 16, "fill_words_CYCLES_MAX": 64*18 + 4 + 16, "FIXTURE_EXTRA": 0},
    }
    defines = {k: v for k, v in {**spec["defines"], **change.pop("defines", {})}.items() if v is not None}
    return {**spec, "defines": defines, **change}


class Folder(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name).resolve()
        self.addCleanup(os.chdir, os.getcwd())
        os.chdir(self.root)

    def package(self, name="native_c", **change):
        folder = self.root / "port" / name
        folder.mkdir(parents=True, exist_ok=True)
        shutil.copy(HERE / "native_routines.c", folder)
        path = folder / "manifest.json"
        path.write_text(json.dumps({k: v for k, v in manifest(**change).items() if v is not None}))
        return path


class ManifestTests(Folder):
    def test_modes(self):
        self.assertFalse(native_c.select(None, None, ROM))
        with self.assertRaisesRegex(ValueError, "needs"):
            native_c.select("on", None, ROM)
        path = self.package()
        for mode, paths in ((None, None), ("on", None), ("on", [path]), (None, [path])):
            self.assertEqual(len(native_c.select(mode, paths, ROM)), 2)
        off = native_c.select("off", [path], ROM)
        self.assertEqual((len(off), off.flags(), off.table(), off.keep([1])), (0, [], "", [1]))
        parser = argparse.ArgumentParser()
        native_c.arguments(parser)
        args = parser.parse_args(["--native-c", "on", "--native-c-manifest", "a", "--native-c-manifest", "b"])
        self.assertEqual((args.native_c, args.native_c_manifest), ("on", [Path("a"), Path("b")]))

    def test_cartridge_hash(self):
        path = self.package()
        with self.assertRaisesRegex(ValueError, "sha256"):
            native_c.select("on", [path], ROM + b"x")
        with self.assertRaisesRegex(ValueError, "sha256"):
            native_c.select("on", [self.package(sha256=None)], ROM)
        path, other = self.package(), self.package("other", sha256="0"*64)
        self.assertEqual(native_c.select("on", [other, path], ROM).path, path)
        with self.assertRaisesRegex(ValueError, "0 manifests"):
            native_c.select("on", [other, path], ROM + b"x")

    def test_digest(self):
        first = native_c.NativeC(self.package(), ROM)
        self.assertEqual(first.digest, native_c.NativeC(self.package(), ROM).digest)
        self.assertEqual(first.digest, native_c.shared.digest(manifest()))
        self.assertNotEqual(first.digest, native_c.NativeC(self.package(defines={"sum_words_CYCLES": SUM_CYCLES+2}), ROM).digest)
        self.assertIn(",".join(map(str, first.digest)), first.table())
        self.assertEqual(first.record()["digest"], first.digest.hex())

    def test_annotations(self):
        bad = ({"sum_words_CYCLES": None}, {"sum_words_CYCLES": 1021}, {"sum_words_CYCLES": 8}, {"sum_words_CYCLES": "N"},
               {"sum_words_CYCLES": 10**7}, {"sum_words_BYTES": None}, {"sum_words_BYTES": 3}, {"sum_words_BYTES": 0},
               {"sum_words_BYTES": 0x82}, {"fill_words_CYCLES_MAX": None}, {"fill_words_CYCLES_MAX": 30},
               {"sum_words_CYCLES_MIN": 20}, {"sum_words_CYCELS": 1}, {"sum_words_DEVICE": 2}, {"fill_words_BYTES": 0x2000})
        for defines in bad:
            with self.subTest(defines=defines), self.assertRaisesRegex(ValueError, "native_c"):
                native_c.NativeC(self.package(defines=defines), ROM)
        for functions in ({f"{SUM:x}@a": "sum_words"}, {f"{SUM+1:x}": "sum_words"}, {"100": "sum_words"},
                          {f"{SUM:x}": "sum_words", f"{FILL:x}": "sum_words"}):
            with self.subTest(functions=functions), self.assertRaises(ValueError):
                native_c.NativeC(self.package(functions=functions), ROM)
        package = native_c.NativeC(self.package(tick_rate={"hz": 144, "native_hz": 60}), ROM)
        self.assertEqual(package.rates, [60, 144])
        with self.assertRaisesRegex(ValueError, "tick_rate"):
            native_c.NativeC(self.package(tick_rate={"hz": 60, "choices": [60, 100]}), ROM)

    def test_hook_collision(self):
        package = native_c.NativeC(self.package(), ROM)
        for pc in (SUM, SUM + SUM_BYTES - 2, FILL + 2):
            with self.assertRaisesRegex(ValueError, "collision"):
                package.refuse_hooks([0x200, pc])
        package.refuse_hooks([0x200, SUM + SUM_BYTES, FILL - 2])

    def test_trace(self):
        package, a, b = native_c.NativeC(self.package(), ROM), b"\1\0\0\0\2\0\0\0", b"\2\0\0\0"
        self.assertTrue(native_c.check_trace(a, b, package) and native_c.check_trace(a, a, native_c.NativeC()))
        self.assertFalse(native_c.check_trace(b, a, package) or native_c.check_trace(a, b, native_c.NativeC()))


@unittest.skipUnless(shutil.which("cl"), "needs an x64 MSVC prompt")
class LinkedTests(Folder):
    """One fixture executable per variant, each against the interpreter's log of the same cartridge."""

    def make(self, name, native=None, cases=(), hooks=False, leaders=()):
        import build
        folder = self.root / name
        folder.mkdir()
        os.chdir(folder)
        native = native or native_c.NativeC()
        _, digest = build.generate(cases, ROM, "on", leaders=leaders, native=native)
        flags = ["/nologo", "/O2", "/MT", "/W4", "/WX", "/std:c11"]
        shards = build.compile_shards([*flags, "/DPLAY"])
        Path("gen_addons.inc").write_text("\n")
        base = KIT.parents[1] / "port/base"
        subprocess.run(["cl", *flags, "/utf-8", "/MP4", "/D_CRT_SECURE_NO_WARNINGS", "/DPLAY", "/DGEN_HOST", "/DGEN_AUDIO",
                        "/DREGION=128", f"/DFIXTURE_HOOK={FILL + 2}", f"/DEXPECTED={digest}u", *native.flags(),
                        *([] if hooks else ["/DGEN_NO_HOOKS"]), "/I.", "/I"+str(KIT), "/I"+str(base),
                        KIT/"machine.c", KIT/"gen_hook.c", HERE/"host_fixture.c", *shards,
                        "/Fe:run.exe", "/link", "/WX"], check=True, stdout=subprocess.DEVNULL)
        Path("rom.bin").write_bytes(ROM)
        return folder

    def play(self, folder, *args, frames=200, code=0):
        result = subprocess.run([folder/"run.exe", "rom.bin", "log.txt", str(frames), *map(str, args)], cwd=folder,
                                capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, code, result.stdout + result.stderr)
        return result.stdout, (folder/"log.txt").read_text().splitlines() if not code else []

    def test_parity(self):
        import build
        package = native_c.NativeC(self.package(), ROM)
        original = self.make("original")
        _, want = self.play(original)
        self.assertEqual(len(want), 200)
        self.assertGreater(len({line.split()[3] for line in want}), 190)  # the machine does change
        import translate
        pcs = []
        for pc in (0x200, 0x300, 0x380, SUM, FILL):         # each straight run, up to the padding
            while item := translate.decode(ROM, pc)[0]:
                pcs.append(pc)
                pc += item[1]
        (self.root/"all.pcs").write_bytes(struct.pack(f"<{len(pcs)}I", *pcs))
        cases = list(build.lift(ROM, self.root/"all.pcs"))
        self.assertTrue({SUM, FILL} < {x.pc for x in cases})
        self.assertEqual(self.play(self.make("translated", cases=cases))[1], want)
        for name, chosen in (("native", ()), ("mixed", cases)):
            with self.subTest(name):
                folder = self.make(name, package, chosen)
                text, got = self.play(folder)
                self.assertEqual(got, want)
                self.assertIn("native_c: 2 compiled native functions, hook_count 0", text)
                self.assertIn("init calls=1 pc=200", text)
                calls, declined = (int(text.split("native_c: ")[-1].split(w)[0].split()[-1]) for w in (" calls", " interpreted"))
                self.assertGreater(calls, 5000)
                self.assertGreater(declined, 200)       # interrupts did land inside
                source = "".join(p.read_text() for p in folder.glob("gen_[0-9]*.c"))
                self.assertIn(f"case {SUM}u: return gen_native_call(0u);", source)
                self.assertNotIn(f"case {SUM+2}u:", source)
        # A state made while a declined routine runs, or anywhere, plays on the same.
        for save in (50, 51, 57):
            text, got = self.play(self.root/"mixed", save, 120)
            at = got.index("loaded")
            self.assertEqual(got[:at], want[:120])
            self.assertEqual(got[at+1:], want[save:])
            self.assertIn("reset calls=1", text)

    def test_planted(self):
        """Two clocks too many change the run, a broken bound stops it, and VInt can be put off to the return."""
        _, want = self.play(self.make("original"))
        wrong = native_c.NativeC(self.package(defines={"sum_words_CYCLES": SUM_CYCLES + 2}), ROM)
        self.assertNotEqual(self.play(self.make("wrong", wrong))[1], want)
        broken = native_c.NativeC(self.package(defines={"FIXTURE_EXTRA": 4000}), ROM)
        self.play(self.make("broken", broken), code=13)
        late = native_c.NativeC(self.package(defines={"sum_words_DEFER_VINT": 1, "fill_words_DEFER_VINT": 1}), ROM)
        text, got = self.play(self.make("late", late, hooks=True))
        self.assertIn(", 0 interpreted", text)
        self.assertEqual(len(got), 200)
        # Every clock is charged, so each field still ends within a routine's length of the original's.
        for a, b in zip(got, want):
            self.assertLess(abs(int(a.split()[2], 16) - int(b.split()[2], 16)), 2000)
        self.assertIn("owned inside=1 outside=0", text)
        # A routine with a device access that never fits in its line always runs as the original.
        device = native_c.NativeC(self.package(defines={"sum_words_DEVICE": 1}), ROM)
        self.assertEqual(self.play(self.make("device", device))[1], want)

    def test_command(self):
        """build.py's own command line: record, then replay with the package against that recording."""
        package = self.package()
        shutil.move(package.parent, self.root/"pkg")        # not where a build looks by itself
        Path("rom.bin").write_bytes(ROM)
        run = [sys.executable, KIT/"build.py", "rom.bin", "fx", "USA", "--frames", "120", "--native-c"]
        result = subprocess.run([*run, "on", "--native-c-manifest", "pkg/manifest.json"], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("native_c: 2 compiled native functions, hook_count 0", result.stdout)
        self.assertTrue(Path("fxplay.exe").exists())
        result = subprocess.run([*run, "on"], capture_output=True, text=True)
        self.assertIn("--native-c on needs", result.stderr)


    def test_generated(self):
        import build
        package = native_c.NativeC(self.package(), ROM)
        os.chdir(self.root)
        with self.assertRaisesRegex(ValueError, "collision"):
            build.generate([], ROM, "on", leaders=[SUM + 4], native=package)
        build.generate([], ROM, "on")
        self.assertFalse(Path("native_table.inc").exists())
        self.assertEqual(Path("gen_sources.txt").read_text(), "")


if __name__ == "__main__":
    unittest.main()
