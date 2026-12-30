"""Unit tests for xbp_compile.py tx_flags_digest and check_tx_flags (gentle migration + invalidation on change).
Nearest existing: port/tools/tests - pure-Python unittest checks with mocked temp files.
"""
import argparse
import hashlib
import json
import pathlib
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import xbp_compile  # noqa: E402
import xbp_pgo  # noqa: E402


class TxFlagsHashTests(unittest.TestCase):
    def test_digest_tracks_flags_and_header_content_not_mtime(self):
        with tempfile.TemporaryDirectory() as d:
            h1 = pathlib.Path(d) / "a.h"
            h2 = pathlib.Path(d) / "b.h"
            h1.write_text("#define X 1\n")
            h2.write_text("#define Y 2\n")
            d0 = xbp_compile.tx_flags_digest(["/DXBP_PORT"], [h1, h2], ["/O2"])
            # Same content, different order of header_paths -> same digest
            d_same = xbp_compile.tx_flags_digest(["/DXBP_PORT"], [h2, h1], ["/O2"])
            self.assertEqual(d0, d_same)
            # Flag change -> different digest
            d_flag = xbp_compile.tx_flags_digest(["/DXBP_PORT", "/DFOO"], [h1, h2], ["/O2"])
            self.assertNotEqual(d0, d_flag)
            # Extra flag change -> different digest
            d_extra = xbp_compile.tx_flags_digest(["/DXBP_PORT"], [h1, h2], ["/O1"])
            self.assertNotEqual(d0, d_extra)
            # Header content change -> different digest
            h1.write_text("#define X 2\n")
            d_hdr = xbp_compile.tx_flags_digest(["/DXBP_PORT"], [h1, h2], ["/O2"])
            self.assertNotEqual(d0, d_hdr)

    def test_gentle_migration_and_invalidation(self):
        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            obj = root / "obj"
            obj.mkdir()
            stamp = root / "tx_flags.sha256"
            tx_c = [root / "fn_1.c", root / "fn_2.c"]
            base_obj = obj / "base_keep.obj"
            tx_objs = [obj / "fn_1.obj", obj / "fn_2.obj"]
            for o in [base_obj, *tx_objs]:
                o.write_bytes(b"obj")

            # Missing stamp with existing .obj files -> gentle migration (writes stamp, keeps all .obj files)
            changed = xbp_compile.check_tx_flags(stamp, obj, "hash-v1", tx_c)
            self.assertFalse(changed)
            self.assertEqual(stamp.read_text().strip(), "hash-v1")
            for o in [base_obj, *tx_objs]:
                self.assertTrue(o.exists())

            # Matching stamp -> no invalidation
            self.assertFalse(xbp_compile.check_tx_flags(stamp, obj, "hash-v1", tx_c))
            for o in [base_obj, *tx_objs]:
                self.assertTrue(o.exists())

            # Changed stamp -> invalidates only non-base sources' .obj files and updates stamp
            self.assertTrue(xbp_compile.check_tx_flags(stamp, obj, "hash-v2", tx_c))
            self.assertEqual(stamp.read_text().strip(), "hash-v2")
            self.assertTrue(base_obj.exists())
            for o in tx_objs:
                self.assertFalse(o.exists())


class ProfileTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = pathlib.Path(tmp.name)
        self.args = xbp_pgo.settings(argparse.Namespace())
        self.clang = self.root / "clang-cl.exe"
        self.clang.touch()
        (self.root / "lld-link.exe").touch()
        self.exe = self.root / "xbp_run.exe"
        self.rsp = self.root / "link.rsp"

    def test_default_driver_and_link_unchanged(self):
        p = xbp_pgo.Plan(self.args, None, {}, None)
        self.assertEqual(p.stamp(None), [])
        batches = [([self.root / "a.c"], ["/O1"])]
        self.assertIs(p.groups(batches, set()), batches)
        cmd = p.command("cl", self.exe, ["g.obj"], ["l.lib"], 2,
                        lambda path, opts: self.assertEqual(opts, ["/nologo", f"/Fe{self.exe}", "g.obj", "l.lib"]))
        self.assertEqual(cmd, ["cl", f"@{self.rsp}", "/link", f"/MAP:{self.root / 'xbp_run.map'}", "/STACK:268435456"])

    def test_profile_snapshot_stamp_and_invalidation(self):
        a = self.args
        a.pgo, a.pgo_profile = "use", self.root / "input.profdata"
        def plan(payload):
            a.pgo_profile.write_bytes(b"\xfflprofi\x81" + payload)
            return xbp_pgo.Plan(a, self.clang, {}, self.root, folder=self.root)
        p = plan(b"first")
        digest = hashlib.sha256(a.pgo_profile.read_bytes()).hexdigest()
        shard = self.root / "shard.c"
        shard.write_text("void f(void) {}")
        p.select([shard], [], [], [])
        p.record(self.root, "stamp")
        self.args.pgo_profile.with_suffix(".profdata.json").write_bytes((self.root / "xbp_pgo.json").read_bytes())
        shard.write_text("void f(void) { return; }")
        with patch("builtins.print") as log:
            p.select([shard], [], [], [])
        self.assertIn("shard.c", str(log.call_args_list))
        self.assertEqual(json.loads((self.root / "xbp_pgo.json").read_bytes())["profile_sha256"], digest)
        self.assertNotEqual(p.stamp(self.clang), plan(b"second").stamp(self.clang))
        self.assertTrue((self.root / f"xbp-{digest}.profdata").read_bytes().endswith(b"first"))
        obj = self.root / "old.obj"
        obj.touch()
        self.assertTrue(xbp_compile.check_tx_flags(self.root / "stamp", self.root, "new", [obj.with_suffix(".c")], True))
        self.assertFalse(obj.exists())

    def test_partition_and_hot_order(self):
        a = self.args
        a.thin_lto = a.hot_layout = a.pgo_native = "on"
        (self.root / "hot.txt").write_text("0x1234 # guest\n")
        files = [self.root / n for n in ("00001234.c", "shard.c", "xbp_call.c", "xbp_thread.c", "game.c", "jump.c")]
        hot, shard, call, thread, game, jump = files
        for f in files:
            f.write_text("setjmp (buf)" if f in (shard, jump) else "")
        with patch.dict("os.environ", {"XB_GEN_HOT": "1"}):
            plan = xbp_pgo.Plan(a, self.clang, {}, self.root)
        plan.select(files[:2], files[2:], files[4:], files[4:])
        self.assertEqual(plan.extra, {game, call})
        groups = plan.groups([(files, ["/O2"])], {hot, shard})
        flags = {src: opts for batch, opts in groups for src in batch}
        for f in (game, call, hot):
            self.assertIn("/clang:-flto=thin", flags[f])
            self.assertIn("/clang:-ffp-model=strict", flags[f])
            self.assertIn("/clang:-ffp-contract=off", flags[f])
            self.assertIn("/clang:-fno-strict-aliasing", flags[f])
        for f in (thread, shard, jump):
            self.assertEqual(flags[f], ["/O2"])
        self.assertIn("/FIxbp_hot.h", flags[hot])
        args = []
        plan.command("cl", self.exe, [], [], 3, lambda path, opts: args.extend(opts))
        for option in ("/threads:3", "/Brepro", "/opt:noicf"):
            self.assertIn(option, args)

    def test_refuse_unsafe_builds(self):
        a = self.args
        a.thin_lto = "on"
        for key, value in (("_CL_", "/fp:fast"), ("CL", "-ffast-math"), ("LINK", "/opt:icf"),
                           ("CCC_OVERRIDE_OPTIONS", "+-ffp-contract=fast")):
            with self.assertRaisesRegex(SystemExit, "unset"):
                xbp_pgo.Plan(a, self.clang, {key: value}, None)
        with self.assertRaisesRegex(SystemExit, "check-mode"):
            xbp_pgo.Plan(a, self.clang, {}, None, True)
        with self.assertRaisesRegex(SystemExit, "clang-cl"):
            xbp_pgo.Plan(a, None, {}, None)

    def test_native_commands_and_unit_timeout(self):
        import core
        ap = argparse.ArgumentParser()
        ap.set_defaults(cmd="build", guest_compiler="clang-cl")
        xbp_pgo.options(ap)
        profile = self.root / "input.profdata"
        profile.write_bytes(b"\xfflprofi\x81profile")
        units = [self.root / name for name in ("xbp_xg.c", "game.c")]
        for unit in units:
            unit.touch()
        common = ["/c", "/fp:strict", "/W4", "/WX", "/O2"]
        llvm = ["/clang:-flto=thin", f"/clang:-fprofile-instr-use={profile.resolve()}",
                "/FIxbp_profile.h", "/clang:-fno-fast-math", "/clang:-ffp-model=strict",
                "/clang:-ffp-contract=off", "/clang:-fno-strict-aliasing", "/clang:-Werror=date-time",
                *xbp_pgo.STALE, "/FIassert.h", "/Ob3", "/GS-", "-mavx2", "-mfma",
                "/clang:-fno-strict-aliasing", "/clang:-ffp-contract=off"]
        for mode, cli, timeout in (("on", [], 3000), ("off", ["--unit-timeout", "7200"], 7200)):
            with self.subTest(mode=mode):
                args = ap.parse_args(["--thin-lto", "on", "--pgo", "use", "--pgo-profile", str(profile),
                                      "--pgo-native", mode, *cli])
                xbp_pgo.validate(ap, args)
                settings = xbp_pgo.settings(args)
                plan = xbp_pgo.Plan(settings, self.clang, {}, self.root)
                plan.select([], units[:1], units[1:], units[1:])
                batches = plan.groups([(units, common[2:])], set())
                with patch.object(core, "paths", create=True) as paths, patch("core.admit.memory", return_value=(0, None)):
                    paths.run_bounded.return_value = 0, "", None
                    response = []
                    xbp_compile.run("cl", common[:2], batches, self.root, self.root, {}, 1, 2,
                                    lambda path, opts: response.extend(opts), self.clang, set(), plan.extra,
                                    unit_timeout=settings.unit_timeout)
                driver = self.clang if mode == "on" else "cl"
                paths.run_bounded.assert_called_once_with([driver, f"@{self.root / 'cl_rsp/00000.rsp'}"],
                                                          timeout, cwd=self.root, env={})
                self.assertEqual(response, common + (llvm if mode == "on" else []) + units)
                stamp = plan.stamp(self.clang)
                with patch.object(xbp_compile, "CLANG_FLAGS", []):
                    self.assertEqual(stamp != plan.stamp(self.clang), mode == "on")

    def test_invalid_unit_timeout(self):
        self.assertEqual(self.args.unit_timeout, 3000)
        ap = argparse.ArgumentParser()
        xbp_pgo.options(ap)
        for bad in ("0", "-1", "nan"):
            with self.subTest(bad=bad), patch("sys.stderr"), self.assertRaises(SystemExit):
                xbp_pgo.validate(ap, ap.parse_args(["--unit-timeout", bad]))


if __name__ == "__main__":
    unittest.main()
