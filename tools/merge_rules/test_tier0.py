"""Tier 0 schema and regression tests, runnable with unittest discovery.

Nearest existing: tools/merge_check.py - executes the policy without planted violations.
"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "port/tools")]
import native_c_manifest as manifest
from merge_rules import hooks


class ManifestTests(unittest.TestCase):
    def test_rate_only(self):
        spec = {"functions": {}, "tick_rate": {"hz": 60, "choices": [60, 120, 144]}}
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp, "manifest.json")
            path.write_text(json.dumps(dict(spec, functions=[])))
            self.assertEqual(manifest.load(path), spec)
            self.assertEqual(manifest.validate(spec), spec)
            self.assertEqual(manifest.digest(dict(spec, functions=[])), manifest.digest(spec))
            self.assertNotEqual(manifest.digest(spec), manifest.digest(dict(spec, tick_rate={"hz": 60})))
            path.with_suffix(".c").touch()
            self.assertEqual(manifest.sources(tmp, manifest.load(path)), [])

    def test_rate_only_guards(self):
        rate = {"hz": 60}
        for functions in ({}, []):
            with self.assertRaises(ValueError):
                manifest.validate({"functions": functions})
            for extra in ({"sources": ["*.c"]}, {"sources": []}, {"on_init": "start"},
                          {"on_reset": "reset"}, {"callbacks": {}}, {"tick_rate": None},
                          {"tick_rate": {"hz": 60, "choices": [60, 60]}}, {"sha256": "bad"}):
                with self.subTest(functions=functions, extra=extra), self.assertRaises(ValueError):
                    manifest.validate({"functions": functions, "tick_rate": rate, **extra})
        for data in ({}, {"functions": None}, {"functions": ["abc"]}, {"functions": False}):
            with self.subTest(data=data), self.assertRaises(ValueError):
                manifest.validate({"tick_rate": rate, **data})

    def test_variants(self):
        data = {"functions": {"abc": "a", "0xABC@eu": "b", "ABC@usa": "c"},
                "tick_rate": {"hz": 30, "choices": [30, 60, 120, 144]},
                "on_init": "start", "on_reset": "reset", "defines": {"REGION": "EU"}}
        spec = manifest.validate(data)
        self.assertEqual(set(spec["functions"]), {"00000abc", "00000abc@eu", "00000abc@usa"})
        self.assertEqual(manifest.digest(data), manifest.digest(dict(reversed(list(spec.items())))))
        self.assertNotEqual(manifest.digest(data), manifest.digest(dict(data, on_init="other")))
        self.assertEqual(len(manifest.digest(spec)), 32)

    def test_ppc(self):
        entry = {"symbol": "fn", "tier": 1, "vmx_in": [0, 127], "vmx_out": [], "keep_tx_fallback": False}
        spec = {"functions": {"82000010": entry}, "game_id": "a", "expected_xex_sha256": "F"*64}
        manifest.validate(spec, game_id="a", binary_sha256="f"*64, alignment=4)
        for checks in ({"game_id": "b"}, {"binary_sha256": "a"*64}):
            with self.assertRaises(ValueError):
                manifest.validate(spec, **checks)
        entry["vmx_in"] = [128]
        with self.assertRaises(ValueError):
            manifest.validate(spec)

    def test_malformed(self):
        with self.assertRaises(ValueError):
            manifest.loads('{"functions":{"abcd":"a","abcd":"b"}}')
        for functions in ({}, {"abc": "a", "0x0abc": "b"}, {"1@": "fn"}, {"1": "bad-name"},
                          {"100000000": "fn"}, {"xyz": "fn"}, {"abc": {"symbol": "fn", "wrap": True}}):
            with self.subTest(functions=functions), self.assertRaises(ValueError):
                manifest.validate({"functions": functions})
        for extra in ({"sha256": "x"}, {"tick_rate": {"hz": 0}}, {"sources": ["../x.c"]},
                      {"sources": ["/x.c"]}, {"unknown": 1}):
            with self.assertRaises(ValueError):
                manifest.validate({"functions": {"1": "fn"}, **extra})
        with self.assertRaises(ValueError):
            manifest.validate({"functions": {"1": "fn"}}, alignment=2)

    def test_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp, "manifest.json")
            p.write_text('{"functions":{"1":"fn"}}', encoding="utf8")
            with self.assertRaises(ValueError):
                manifest.load(p)
            p.with_suffix(".c").touch()
            self.assertEqual(manifest.load(p)["functions"], {"00000001": "fn"})


class GateTests(unittest.TestCase):
    call = "gc_hook_add(OWNER, 0xABCu, NULL, NULL, view, NULL);"
    path = "a/port/addons/one.c"
    package = {"a/port/native_c/manifest.json": '{"functions":{"abc@us":"fn"}}'}

    def test_tables(self):
        for table in ("wrap", "native", "move_tables", "tx_edits"):
            entry = {table: {"0xabc": "fn"}}
            for name, data in (("game.json", entry), ("overlays.json", {"overlays": [{"id": "a", **entry}]})):
                with self.subTest(name=name, table=table):
                    files = {f"a/port/{name}": json.dumps(data)}
                    self.assertTrue(hooks.compare(files, {}))
                    self.assertFalse(hooks.compare(files, files))
                    self.assertIn("collision", hooks.compare(files | self.package, files)[0])

    def test_patch_file(self):
        before = {"port/game.json": '{"tx_edits":["edits.json"]}', "port/edits.json": '{"edits":[]}'}
        after = before | {"port/edits.json": '{"edits":[{"func":"12","replace":"x"}]}'}
        self.assertTrue(hooks.compare(after, before))
        self.assertFalse(hooks.compare(before, after))

    def test_code(self):
        for call in (self.call, "port_hook_call(\n0xabc, 0, pre, 0);", "xb_patch_code(0xabc, p);",
                     "code_patch32(0xabc, x);", "write_code(0xabc, 4);", "df_w16(site, LOAD);"):
            self.assertTrue(hooks.compare({self.path: call}, {}), call)
        self.assertFalse(hooks.compare({self.path: "int gc_hook_add(u32 owner, u32 addr);"}, {}))
        self.assertFalse(hooks.compare({self.path: f'// {self.call}\n"{self.call}" /* {self.call} */'}, {}))

    def test_collision(self):
        self.assertIn("collision", hooks.compare({"a/game.json": '{"wrap":{"abc":"fn"}}'} | self.package, {})[0])
        for call in (self.call, "#define ADDRESS 0xabcu\n" + self.call.replace("0xABCu", "ADDRESS")):
            legacy = {self.path: call}
            self.assertIn("collision", hooks.compare(legacy | self.package, legacy)[0])
            self.assertIn("collision", hooks.compare(legacy | self.package, legacy | self.package)[0])
            other = {"b/port/a.c": call}
            self.assertFalse(hooks.compare(other | self.package, other))

    def test_address_arrays(self):
        for path, source in (("a/port/addons/build.py", "HOOK_PCS = (0xabc, 0xdef,)"),
                             (self.path, "static const u32 pcs[] = {0xabc, 0xdef}; gen_hook_add(owner, pcs, n, fn);")):
            before = {path: source}
            after = {path: source.replace("0xabc, ", "")}
            self.assertIn("collision", hooks.compare(before | self.package, before)[0])
            self.assertFalse(hooks.compare(after, before))
            self.assertTrue(hooks.compare(before, after))

    def test_shrinking_allowance(self):
        one = {self.path: self.call}
        two = {self.path: self.call * 2}
        self.assertFalse(hooks.compare(one, two))
        self.assertTrue(hooks.compare(two, one))
        self.assertTrue(hooks.compare({self.path: self.call.replace("ABC", "ABD")}, one))
        self.assertTrue(hooks.compare({self.path: self.call.replace("view", "cheat")}, one))
        self.assertTrue(hooks.compare({"b/port/a.c": self.call}, one))

    def test_git_gate(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            def git(*args):
                subprocess.run(["git", "-c", "user.name=test", "-c", "user.email=test@example.org", *args],
                               cwd=root, check=True, capture_output=True)
            def gate():
                return subprocess.run([sys.executable, ROOT/"tools/merge_check.py", "--hooks-only",
                                       "--root", root, "--base", "HEAD"], capture_output=True, text=True)
            git("init", "-q")
            p = root / "addon.c"
            p.write_text(self.call, encoding="utf8")
            git("add", ".")
            git("commit", "-qm", "legacy")
            p.write_text("", encoding="utf8")
            self.assertEqual(gate().returncode, 0)
            git("commit", "-qam", "retire")
            p.write_text(self.call, encoding="utf8")
            self.assertIn("REFUSED hooks:", gate().stdout)
            p.write_text("", encoding="utf8")
            (root/"overlays.json").write_text('{"native":{"abc":"f"}}', encoding="utf8")
            git("add", ".")
            self.assertIn("REFUSED hooks:", gate().stdout)


if __name__ == "__main__":
    unittest.main()
