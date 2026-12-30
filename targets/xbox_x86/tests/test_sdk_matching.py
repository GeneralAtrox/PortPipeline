"""Synthetic XDK table and real build passes, including the native_c toggle."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

X = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(X / "port/tools"), str(X.parents[1] / "port/tools")]
import xbp_native_c
import xbp_native_lib as lib
import xbp_native_math as math
import xbp_math_profile as profile
from xbp_bound import classify

PC = 0x10000


class SDK(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = root = Path(tmp.name)
        self.unit = root / "00010000.c"
        self.unit.write_text('void xb_fn_00010000(XbCpu *c)\n{\n    xb_fld32(c, 0u);\n}\n')
        (root / "lib").mkdir()
        self.tsv = root / "lib/xdk_functions.tsv"
        self.tsv.write_text("header\n00010000\tfunc\tD3DX8:x.lib\tx.obj\t8\tunique\n")
        self.info = dict(base=PC, image_size=8, title="fixture", xbe_sha256="0"*64)
        (root / "image.json").write_text(json.dumps(self.info))
        (root / "image.bin").write_bytes(b"abcdefgh")
        self.digest = lib.body_hash(b"abcdefgh", self.info, PC, 8)
        self.db = root / "known.json"
        self.record = dict(library="D3DX8", name="func", length=8)
        self.db.write_text(json.dumps({"bodies": {self.digest: self.record}}))
        replacement = patch.object(lib, "KNOWN", self.db)
        replacement.start()
        self.addCleanup(replacement.stop)
        package = root / "native_c"
        package.mkdir()
        (package / "manifest.json").write_text('{"functions":{"10000":"hand"}}')
        (package / "hand.c").write_text("void hand(void) {}\n")

    def kit(self, mode):
        native = xbp_native_c.NativeC(self.root, mode, None, None)
        return SimpleNamespace(game=self.root, variant=self.root, obj=self.root, wsdir=self.root, native_c=native,
                               native_math_functions=None, native_math="off", native_lib="on", native_x87="off")

    def stage(self, kit, inputs):
        return math.stage(kit, inputs, {}, [], {}, X / "port/runtime")

    def test_boundary(self):
        self.assertEqual(classify("_D3DDevice_Swap@4", "D3D8"), "present")
        self.assertEqual(classify("_DirectSoundCreate@12", "DSOUND"), "dsound_create")
        self.assertEqual(classify("_XInputOpen@16", "XAPILIB"), "xin_open")
        self.assertIsNone(classify("func", "D3DX8"))

    def test_manifest_tick_rate(self):
        path = self.root / "native_c/manifest.json"
        flat = self.kit("on").native_c
        canonical = b'{"functions":{"00010000":"hand"}}'
        self.assertEqual(flat.digest, hashlib.sha256(canonical).digest())
        for hz, choices in [(60, [60, 120, 144]), (30, [30, 60, 120, 144])]:
            with self.subTest(hz=hz):
                spec = dict(flat.spec, tick_rate={"hz": hz, "choices": choices})
                path.write_text(json.dumps(spec))
                rated = self.kit("on").native_c
                self.assertEqual(rated.functions, flat.functions)
                self.assertEqual(rated.sources, flat.sources)
                self.assertEqual(rated.digest, xbp_native_c.manifest.digest(spec))
                self.assertNotEqual(rated.digest, flat.digest)
        path.write_text(json.dumps(dict(flat.spec, tick_rate={"hz": 60, "choices": [60, 60]})))
        with self.assertRaisesRegex(SystemExit, "distinct simulation rates"):
            self.kit("on")

    def test_toggle(self):
        with self.assertRaisesRegex(ValueError, "native_c"):
            self.stage(self.kit("on"), [])  # Native PC already removed by gen_xbox_x86.
        kit = self.kit("off")
        result = self.stage(kit, [self.unit])
        self.assertEqual(result, [self.root / "nlib" / self.unit.name])
        self.assertEqual(kit.native_c.sdk, {PC})
        summary = json.loads((self.root / "nlib/native_lib.json").read_text())
        self.assertEqual((summary["hook_count"], summary["patch_count"]), (0, 0))
        with self.assertRaisesRegex(SystemExit, "collision"):
            kit.native_c.declared_hooks(["10000"])
        with self.assertRaisesRegex(ValueError, "collision"):
            self.stage(kit, [self.unit])
        kit = self.kit("on")
        kit.native_math, kit.native_math_functions = "check", {PC: {"routine": profile.STRETCH}}
        with self.assertRaisesRegex(SystemExit, "collision"):
            self.stage(kit, [])

    def test_learn(self):
        args = SimpleNamespace(ws=self.root, game_dir=self.root, units=self.root, manifest=None,
                               raw=False, protected=None, report=self.root / "learn.json")
        original = self.db.read_bytes()
        with self.assertRaisesRegex(ValueError, "collision"):
            lib.learn(args)
        self.assertFalse(args.report.exists())
        (self.root / "native_c/manifest.json").unlink()
        cfg = self.root / "game.json"
        cfg.write_text('{"hooks":["10000"]}')
        with self.assertRaisesRegex(ValueError, "collision"):
            lib.learn(args)
        cfg.write_text("{}")
        lib.learn(args)
        report = json.loads(args.report.read_text())
        self.assertEqual(report["native"], 1)
        self.assertEqual(report["signatures"][0]["hash"], self.digest)
        self.assertEqual(original, self.db.read_bytes())

    def test_whole_body_masks_only_known_fields(self):
        code = bytearray(b"\x11\x22" + (PC + 8).to_bytes(4, "little") + b"\x10\x00")
        digest = hashlib.sha256(code[:2] + b"\xaa"*4 + code[6:]).hexdigest()
        routine = {"bodies": {digest: {"length": 8, "loads": {2: 42}, "code": {}}}}
        info = dict(base=PC, image_size=12)
        image = code + (42).to_bytes(4, "little")
        self.assertTrue(profile.is_body(routine, image, info, PC))
        for i in (0, 1, 2, 6, 7, 8):
            altered = image.copy()
            altered[i] ^= 1
            self.assertFalse(profile.is_body(routine, altered, info, PC))
        self.assertFalse(profile.is_body(routine, image[:-1], info, PC))

    def test_bad_signatures(self):
        for start, length in [(PC-1, 1), (PC, 0), (PC+4, 5)]:
            with self.assertRaises(ValueError):
                lib.body_hash(b"abcdefgh", self.info, start, length)
        for key, value in [("name", "other"), ("library", "LIBCMT"), ("length", 7)]:
            known = {self.digest: dict(self.record, **{key: value})}
            self.assertFalse(lib.survey([self.unit], self.root, self.root, known)[0])
        self.tsv.write_text(self.tsv.read_text().replace("unique", "ambiguous"))
        self.assertFalse(lib.survey([self.unit], self.root, self.root, None)[0])

    @unittest.skipUnless(sys.platform == "win32", "MSVC x64")
    def test_registry(self):
        import build_native
        fixture = self.root / "registry.c"
        fixture.write_text('''#include "xbp.h"
#include "xbp_hook.h"
static void entry(XbCpu *cpu) { (void)cpu; }
static void before(XbCpu *cpu, u32 a, void *ctx) { (void)cpu; (void)a; (void)ctx; }
const u32 xbp_fn_count = 2;
const XbpFn xbp_fn_table[] = {{0x10000u,0,entry}, {0x10001u,0,entry}};
void xbp_disc_hook_remove(u32 owner) { (void)owner; }
int main(void) {
    if (xbp_hook_add(1, 0x10000u, before, NULL, NULL, NULL) || xbp_hook_count) return 1;
    return !xbp_hook_add(1, 0x10001u, before, NULL, NULL, NULL);
}
''')
        for mode in ("off", "on"):
            native = self.kit(mode).native_c
            if mode == "off":
                native.reserve_sdk([PC])
            native.units(self.root, [], {})
            exe = self.root / "registry.exe"
            args = ["/nologo", "/O2", "/std:c11", "/utf-8", "/W4", "/WX", "/DXBP_PORT",
                    "/Fo" + str(self.root) + "/", "/Fe" + str(exe)]
            args += ["/I" + str(p) for p in (self.root, X / "runtime", X / "port/runtime", X.parents[1] / "port/base")]
            args += [str(fixture), str(X / "port/runtime/xbp_hook.c")]
            ok, lines = build_native.cl_step(build_native.vcvars64(64), "registry", args, self.root, 90)
            self.assertTrue(ok, "\n".join(lines))
            subprocess.run([exe], cwd=self.root, timeout=10, check=True, creationflags=subprocess.CREATE_NO_WINDOW)
