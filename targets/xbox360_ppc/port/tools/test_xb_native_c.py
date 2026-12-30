"""Image-free native_c checks. In a VS shell also link and execute both dispatch paths.
Nearest existing: test_xb_catalog.py verifies addresses but does not exercise the generated functions.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import xb_catalog
import xb_native_c

PC = 0x82000010
DIGEST = hashlib.sha256(b"synthetic").hexdigest()
PORT = Path(__file__).resolve().parents[1]


class TestNative(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = root = Path(tmp.name)
        self.pack = root / "native_c"
        self.pack.mkdir()
        self.path = self.pack / "manifest.json"
        self.spec = {"expected_xex_sha256": DIGEST, "functions": {"0x82000010": {"symbol": "nc_add"}},
                     "on_init": "start", "on_reset": "restart"}
        self.path.write_text(json.dumps(self.spec))
        (self.pack / "add.c").write_text("""static u64 bias;
void start(void) { bias = 8; }
void restart(void) { bias = 9; }
u64 nc_add(u64 x, f64 y) { return x + (u64)y + bias; }
""")
        (root / "project.json").write_text('{"target":"xbox360_ppc","ghidra_name":"synthetic"}')
        (root / "image.bin").write_bytes(b"synthetic")
        (root / "image.json").write_text('{"entry_point":0,"execution":{"title_id":1,"media_id":2}}')
        with patch.dict(os.environ, DECOMP_PROJECT=str(root)):
            import gen_xbox
        self.gen = gen_xbox
        kit = self.kit = gen_xbox.Kit(root, root / "out", root)
        kit.ws = SimpleNamespace(imports=[{"library": "xam"}])
        kit.eh = []
        self.tx = kit.gen / "fn_82000010.c"
        sig = "u64 fn_82000010(u64 arg_r3, f64 arg_f2)"
        thunk = gen_xbox.x360_check.gen_thunk({
            "name": "fn_82000010", "signature": sig, "ret": "u64",
            "params": [{"storage": "r3", "kind": "u64"}, {"storage": "f2", "kind": "f64"}]})
        self.tx.write_text('#include "tc_rt.h"\n' + sig + "\n{ return arg_r3 + (u64)arg_f2; }\n" +
                           thunk.replace("tc_thunk(", "xg_82000010("))

    def generate(self, mode):
        k = self.kit
        k.native_mode = mode
        with patch.dict(os.environ, XB_SHADER_BYTECODE="0"), patch.object(self.gen.shader_convert, "c_table", return_value=""):
            self.assertEqual(k.write_tables(), [PC])
        tables = (k.gen / "tables.c").read_text()
        self.assertEqual(xb_catalog.dispatch(tables), ({PC}, []))
        return k.nc.select([self.tx], set()) + k.nc.units

    def test_rate_only(self):
        (self.pack / "add.c").unlink()
        spec = {"expected_xex_sha256": DIGEST, "functions": {},
                "tick_rate": {"hz": 60, "choices": [60, 120, 144]}}
        digest = xb_native_c.manifest_api.digest(spec)
        tables = self.kit.gen / "tables.c"
        for mode, functions in (("on", {}), ("off", []), (None, [])):
            self.path.write_text(json.dumps(dict(spec, functions=functions)))
            self.generate(mode)
            nc = self.kit.nc
            enabled = mode != "off"
            self.assertEqual(nc.spec, spec)
            self.assertEqual(nc.sources, [])
            self.assertFalse(nc.glue.exists())
            self.assertEqual(nc.select([self.tx, tables], set()) + nc.units, [self.tx, tables])
            self.assertEqual(nc.digest, digest if enabled else None)
            text = tables.read_text()
            self.assertIn("xb_manifest_rates[] = {60,120,144,0}", text)
            self.assertEqual("xb_manifest_digest[32]" in text, enabled)
            self.assertEqual("void xb_native_c_init(void)" in text, enabled)
            runtime = [PORT / "runtime" / name for name in ("xb_main.c", "console_x360.c")]
            groups = self.gen.compile_groups([], runtime, set(), {}, units=nc.units)
            for flags, _, _ in groups:
                self.assertEqual("/DXB_NATIVE_C" in flags, enabled)
            for field in ("native_c_count", "hook_count", "patch_count", "observer_count"):
                self.assertIn(field + ": 0", text)
            self.assertIn("native_c_digest: " + (digest if enabled else bytes(32)).hex(), text)
            self.assertIn("sim_hz: 60,120,144", text)
            self.assertTrue(nc.changed)
            nc.mark()
            xb_native_c.check_run(self.kit)
            self.path.write_text(json.dumps(dict(spec, tick_rate={"hz": 60})))
            if mode:
                with self.assertRaisesRegex(SystemExit, "differs"):
                    xb_native_c.check_run(self.kit)

    def test_rate_only_guards(self):
        spec = {"expected_xex_sha256": DIGEST, "functions": [], "tick_rate": {"hz": 60}}
        for mode in ("on", "off"):
            for change in ({"expected_xex_sha256": "f" * 64}, {"tick_rate": {"hz": 123}},
                           {"on_init": "start"}, {"on_reset": "restart"}, {"sources": ["add.c"]}):
                self.path.write_text(json.dumps(spec | change))
                with self.subTest(mode=mode, change=change), self.assertRaises(SystemExit):
                    self.generate(mode)
            for key in ("expected_xex_sha256", "tick_rate"):
                self.path.write_text(json.dumps({k: v for k, v in spec.items() if k != key}))
                with self.subTest(mode=mode, key=key), self.assertRaises(SystemExit):
                    self.generate(mode)

    def test_toggle(self):
        k = self.kit
        for mode in ("on", "off", None):
            units = self.generate(mode)
            self.assertTrue(k.nc.changed)
            self.assertEqual(self.tx in units, mode == "off")
            self.assertEqual(k.nc.glue.exists(), mode != "off")
            if mode != "off":
                glue = k.nc.glue.read_text()
                self.assertIn("return nc_add(arg_r3, arg_f2);", glue)
                self.assertIn("nc_add(r[0], f[1])", glue)
                self.assertNotIn("hook", glue)
            if shutil.which("cl"):
                self.run_program(units, mode != "off")
            k.nc.mark()

    def run_program(self, units, native):
        k = self.kit
        test = self.root / "check.c"
        test.write_text("""#include "xb.h"
#include "xb_native_c_rt.h"
u64 fn_82000010(u64, f64);
int main(void) {
    u64 r[8] = {7}, answer = 0;
    f64 f[13] = {0, 2}, fp = 0;
#ifdef TEST_NATIVE
    xb_native_c_init();
    if (fn_82000010(7, 2) != 17) return 1;
    xb_native_c_reset();
#else
    if (fn_82000010(7, 2) != 9) return 1;
#endif
    xb_fn_table[0].fn(r, f, &answer, &fp);
    return answer != EXPECTED;
}
""")
        subprocess.run(["cl", "/nologo", "/W4", "/WX", "/DTC_PORT", "/O2", "/fp:strict",
                        *(["/DTEST_NATIVE", "/DEXPECTED=18"] if native else ["/DEXPECTED=9"]),
                        f"/I{PORT / 'runtime'}", f"/I{PORT.parent / 'runtime'}", f"/I{k.gen}", f"/I{PORT.parents[2] / 'port/base'}",
                        test, k.gen / "tables.c", *units], cwd=self.root, check=True)
        subprocess.run([self.root / "check.exe"], cwd=self.root, check=True)

    def test_guards(self):
        for change in ({"expected_xex_sha256": "a" * 64}, {"sources": ["../check.c"]},
                       {"functions": {"82000010": "bad name"}}, {"functions": {"82000014": "wrong"}},
                       {"functions": {"82000010": {"symbol": "nc_add", "vmx_in": [2]}}},
                       {"functions": {"82000010": "a", "0x82000010": "b"}}):
            self.path.write_text(json.dumps(self.spec | change))
            with self.subTest(change=change), self.assertRaises(SystemExit):
                self.generate("on")
        self.assertEqual(self.generate("off"), [self.tx])

    def test_tier0_identity(self):
        self.spec.update(defines={"DISTANCE": 3}, tick_rate={"hz": 30, "choices": [30, 60, 144]})
        self.spec["functions"]["0x82000010"].update(tier=1, vmx_in=[], vmx_out=[])
        self.path.write_text(json.dumps(self.spec))
        self.generate("on")
        digest = xb_native_c.manifest_api.digest(self.spec)
        self.assertEqual(len(digest), 32)
        self.assertEqual(self.kit.nc.digest, digest)
        self.assertIn(", ".join(map(str, digest)), (self.kit.gen / "tables.c").read_text())
        self.assertIn("#define DISTANCE 3", (self.kit.gen / "native_c_abi.h").read_text())
        self.path.write_text(json.dumps(self.spec, sort_keys=True, indent=4).replace("0x82000010", "82000010"))
        self.generate("on")
        self.assertEqual(self.kit.nc.digest, digest)
        self.generate("off")
        self.assertIsNone(self.kit.nc.digest)
        self.assertNotIn("xb_manifest_digest", (self.kit.gen / "tables.c").read_text())
        for entry in ({"tier": []}, {"vmx_in": [128]}, {"keep_tx_fallback": 1}):
            self.spec["functions"] = {"82000010": {"symbol": "nc_add", **entry}}
            self.path.write_text(json.dumps(self.spec))
            with self.assertRaises(SystemExit):
                self.generate("on")

    def test_collisions(self):
        for name, source in (("native.json", '{"0X82000010":"old"}'),
                             ("game.json", '{"patches":{"82000010":"old"}}'),
                             ("legacy.c", "xb_hook_add(0, 0x82000010u, old);"),
                             ("legacy.c", "if (xb_fn_table[i].addr==0x82000010u) xb_fn_table[i].fn = old;"),
                             ("legacy.c", "#define SITE 0x82000010u\npatch_code(SITE, 1);")):
            path = self.root / name
            path.write_text(source)
            for mode in ("on", "off", None):
                with self.subTest(source=source, mode=mode), self.assertRaisesRegex(SystemExit, "collision"):
                    self.generate(mode)
            path.unlink()

    @unittest.skipUnless(shutil.which("cl"), "needs VS x64")
    def test_version(self):
        # Exercise the console's real initializer and the host's --version
        # branch without linking any startup, asset or window code.
        base = PORT.parents[2] / "port/base"
        console = (PORT / "runtime/console_x360.c").read_text()
        identity = console[console.index("extern const char xb_cli_version"):console.index("/* ---- run state")]
        host = (base / "host_main.cpp").read_text(encoding="utf-8")
        start = host.index('if (has_flag(argc, argv, "--version"))')
        version = host[start:host.index("\n    }", start)+6]
        self.spec["tick_rate"] = {"hz": 30, "choices": [30, 60, 144]}
        self.path.write_text(json.dumps(self.spec))
        for mode, hooks, patches in (("on", 0, 0), ("off", 0, 0), ("on", 4, 2)):
            if hooks:
                (self.root / "native.json").write_text('{"82000020":"wrapper"}')
                (self.root / "xb_game.h").write_text("#define XB_D3D_STATES_3529 1\n")
                (self.root / "legacy.c").write_text(
                    "xb_hook_add(0,0x82000024u,old);\npatch_code(0x82000028u,1);\n"
                    "if (xb_fn_table[i].addr==0x82000030u) xb_fn_table[i].fn=old;\n")
                (self.root / "game.json").write_text('{"code_patches":{"82000034":"old"}}')
            self.generate(mode)
            probe = self.root / "version.cpp"
            probe.write_text('\n'.join(['#include <cstdio>', '#include "rate_options.h"',
                '#define XB_GAME_NAME "fixture"', *self.kit.nc.identity(self.root),
                '#define XB_NATIVE_C' if mode == "on" else '', identity,
                'int main(int argc, char **argv) {',
                'auto has_flag = [](int n, char **v, const char *s) { return n==2 && !strcmp(v[1],s); };',
                'if (!!port_console.native_c_digest != %d) return 3;' % (mode == "on"), version,
                'std::printf("%s\\n", port_console.version); return 0; }']))
            subprocess.run(["cl", "/nologo", "/std:c++20", "/EHsc", "/O2", "/W4", "/WX",
                            f"/I{base}", probe], cwd=self.root, check=True)
            lines = subprocess.check_output([self.root / "version.exe", "--version"], text=True).splitlines()
            base_lines = ["xbox360 kit 1", f"hook_count: {hooks}", f"patch_count: {patches}"]
            digest = xb_native_c.manifest_api.digest(self.spec) if mode == "on" else bytes(32)
            rates = "30,60,144" if mode == "on" else "60,30,50,120,144"
            self.assertEqual(lines, base_lines + [f"native_c_count: {int(mode == 'on')}",
                             f"native_c_digest: {digest.hex()}", "observer_count: 0", f"sim_hz: {rates}"])
            normal = subprocess.check_output([self.root / "version.exe"], text=True)
            self.assertEqual(normal.splitlines(), base_lines)

    def test_explicit_fallback(self):
        self.spec["functions"]["0x82000010"]["keep_tx_fallback"] = True
        self.kit.native_manifest = self.pack / "other.json"
        self.kit.native_manifest.write_text(json.dumps(self.spec))
        units = self.generate(None)
        self.assertTrue(any("fn_82000010_tx" in u.read_text() for u in units))
        before = self.kit.nc.stamp
        (self.pack / "add.c").write_text("/* changed */")
        self.assertNotEqual(before, xb_native_c.NativeC(self.root, DIGEST, manifest=self.kit.native_manifest).stamp)


if __name__ == "__main__":
    unittest.main()
