"""Small Dreamcast generator fixtures. No build, emulator or game files required."""
import os
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "port/tools"))
import dc_native_c as dc
import dc_sh4 as sh
import native_c_manifest as shared


class Manifest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.cfg = {"dir": self.root}
        self.folder = self.root / "native_c"
        self.folder.mkdir()
        self.path = self.folder / "manifest.json"
        (self.folder / "step.c").write_text("u32 step(void) { return 4; }")
        self.path.write_text(json.dumps({"functions": {"0X8C000010": "step"},
                                         "tick_rate": {"hz": 30, "choices": [30, 50, 60, 120, 144]}}))

    def test_digest(self):
        n = dc.NativeC(self.cfg)
        self.assertEqual(n.functions, {"8c000010": "step"})
        self.assertEqual(n.digest, shared.digest(shared.load(self.path)))
        self.assertIn(", ".join(f"0x{x:02x}" for x in n.digest), n.table({}, {}))
        self.assertEqual(n.config(), "#define PORT_DC_NATIVE_C 1\n")
        self.assertEqual(n.place(["8c000010"], ["8c000010"], {}), ([], []))
        self.assertEqual(n.wire({}, {}, {"8c000010": ""}, set())[0], n.functions)

    def test_lodoss(self):
        folder = Path(os.environ.get("DP_LODOSS_NATIVE_C", "lodoss-not-set"))
        if not folder.exists():
            self.skipTest("external Lodoss staging directory unavailable")
        for name, expected in [
            ("manifest.json", "941e2470b6afe61b3b0601c04a19fae9ab44a7607dccdf1100a9ca0b281f7639"),
            ("manifest_usa.json", "28c3a74a0b021136bb76ab856316cf4e3fadb679ac33c94846de41f4ed9ede93")]:
            spec = shared.load(folder / name)
            n = dc.NativeC(dict(self.cfg, boot_sha256=[spec["sha256"]]), "on", folder / name)
            self.assertEqual(len(n.functions), 31)
            self.assertEqual(n.digest.hex(), expected)
            self.assertEqual(n.digest, shared.digest(spec))

    def test_collisions(self):
        for cfg in ({"wrap": {"8c000010": "alias"}}, {"wide_cull": {"functions": ["8c000010"]}},
                    {"tx_edits": {"edits": {"8c000010": [{}]}}},
                    {"move_tables": [{"ends": ["8c000010@8c00001a"], "counts": []}]}):
            with self.subTest(cfg=cfg), self.assertRaises(dc.NativeCError):
                dc.NativeC(dict(self.cfg, **cfg))
        source = self.root / "host.c"
        for text in ("port_hook_call(0, f, 0, 0);", "port_hook_call(0x0c000010u, f, 0, 0);", "dc_hook_add(1, 0xac000010, f, 0, 0, 0);",
                     "#define ADDR 0x8c000010u\nport_hook_call(ADDR, f, 0, 0);"):
            source.write_text(text)
            with self.assertRaises(dc.NativeCError):
                dc.NativeC(dict(self.cfg, sources=[source]))
        (self.root / "addons").mkdir()
        (self.root / "addons/hook_sites.json").write_text('["8c000010"]')
        with self.assertRaises(dc.NativeCError):
            dc.NativeC(self.cfg)

    def test_table(self):
        source = self.root / "online.c"
        source.write_text("static const Hook sites[] = {{0x8c000012u,a,b}, {0x8c000012u,b,c}};\n"
                          "dc_hook_add(owner, sites[i].addr, f, 0, 0, 0);\npatch_projectile(p);")
        cfg = dict(self.cfg, sources=[source])
        n = dc.NativeC(cfg)
        self.assertEqual(n.hooks, ["8c000012", "8c000012"])
        self.assertEqual((n.patches, n.observers), ([], []))  # dc_hook_add sites observe nothing
        source.write_text(source.read_text().replace("8c000012", "8c000010"))
        with self.assertRaises(dc.NativeCError):
            dc.NativeC(cfg)

    def test_native_source_registration(self):
        (self.folder / "step.c").write_text("u32 step(void) { port_hook_call(0x8c000014u, f, 0, 0); return 0; }")
        with self.assertRaises(dc.NativeCError):
            dc.NativeC(self.cfg)

    def test_hardware_and_guest_counts(self):
        source = self.root / "device.c"
        source.write_text("void device(void) {}\n")
        cfg = dict(self.cfg, hardware={"8c000020": "device"}, sources=[source])
        n = dc.NativeC(cfg)
        self.assertIn("hook_count: 0, patch_count: 0, hardware_hle_count: 1", n.report({})[0])
        self.assertEqual(n.config().splitlines(), ["#define PORT_DC_HARDWARE_HLE 1", "#define PORT_DC_NATIVE_C 1"])
        (self.root / "include").mkdir()
        (self.root / "include/port_config.h").write_text("#define PORT_GAME 1")
        self.assertEqual(dc.build_counts(cfg, self.root, self.root, []), "/DNDEBUG /DPORT_DC_HARDWARE_HLE=1")
        with self.assertRaises(dc.NativeCError):
            dc.NativeC(dict(cfg, hardware={"0c000010": "device"}))
        cfg["wrap"] = {"8c000030": "wrap"}
        self.assertIn("hook_count: 1", dc.NativeC(cfg).report({})[0])
        source.write_text(source.read_text() + "void install(void) { port_hook_call(0x8c000020u, f, 0, 0); }")
        n = dc.NativeC(cfg)
        self.assertEqual(n.hooks, ["8c000030", "8c000020"])
        self.assertIn("#define PORT_DC_HOOKS 2", n.config())
        self.assertIn("#define PORT_DC_OBSERVERS 1\n", n.config())
        self.assertIn("/DPORT_DC_HOOKS=2", dc.build_counts(cfg, self.root, self.root, []))
        self.assertIn("/DPORT_DC_OBSERVERS=1", dc.build_counts(cfg, self.root, self.root, []))
        with self.assertRaises(dc.NativeCError):
            dc.NativeC(dict(cfg, wrap={"8c000010": "wrap"}))

    def test_counts(self):
        cfg = dict(self.cfg, wrap={"8c000100": "alias"}, tx_edits={"edits": {"8c000012": [{}, {}]}})
        self.assertEqual(dc.NativeC(cfg).config().splitlines(),
                         ["#define PORT_DC_HOOKS 1", "#define PORT_DC_PATCHES 2", "#define PORT_DC_NATIVE_C 1"])

    def test_legacy_counts(self):
        cfg = dict(self.cfg, wrap={"8c000100": "alias"})
        self.assertEqual(dc.NativeC(cfg, "off").config(), "")
        (self.root / "include").mkdir()
        (self.root / "include/port_config.h").write_text("#define PORT_GAME 1")
        flags = dc.build_counts(cfg, self.root, self.root, [])
        self.assertEqual(flags, "/DNDEBUG /DPORT_DC_HOOKS=1 /DPORT_DC_PATCHES=0")
        (self.root / "CMakeCache.txt").write_text("CMAKE_C_FLAGS_RELEASE:STRING=" + flags)
        switched = []
        dc.build_counts(cfg, self.root, self.root, switched)
        dc.build_counts(self.cfg, self.root, self.root, switched)
        self.assertEqual(switched, [False, True])

    def test_off_and_absent(self):
        def generated(mode):
            cfg = dict(self.cfg)
            n = dc.NativeC(cfg, mode)
            self.assertEqual(cfg, self.cfg)
            self.assertEqual(n.digest, bytes(32))
            self.assertEqual(n.place(["foo"], ["bar"], {}), (["foo"], ["bar"]))
            self.assertEqual(n.wire({}, {}, {}, {}), ({}, {}))
            units = n.write(self.root / "gen", None, {}, {}, {}, self.fail)
            return (n.config() + n.cmake(units, "") + "".join(n.report({}))).encode()
        self.assertEqual(generated("off"), b"")
        self.path.unlink()
        self.assertEqual(generated(None), b"")
        with self.assertRaises(dc.NativeCError):
            generated("on")

    def test_reject_non_sh4(self):
        for funcs in ('"1":"step"', '"2@X":"step"', '"2":"step","2":"step"',
                      '"2":{"symbol":"step"}', '"8c000010":"step","0c000010":"other"'):
            self.path.write_text('{"functions":{' + funcs + '}}')
            with self.assertRaises(dc.NativeCError):
                dc.NativeC(self.cfg)


class Instructions(unittest.TestCase):
    def test_forward(self):
        ir = ("/* SH-4 scratch registers use runtime state. */\n"
              "r0 = tc_call(r3, &a);\nr4 = 1u;\na.r[0] = r4;\na.r[1] = r5;\nr0 = tc_call(r2, &a);")
        result = sh.forwarded(ir)
        self.assertIn("r5 = sh4_r(5);", result)
        self.assertNotIn("r4 = sh4_r(4);", result)
        self.assertEqual(sh.forwarded(result), result)

    def test_caller_flag(self):
        ir = "u32 t = 0;\n/* 8c000040  bt/s 0x8c00004a; 8c000042  nop */\nif (!t) {"
        self.assertIn("t = sh4_t()", sh.incoming_t(ir))
        own = ir.replace("\n/*", "\nt = r5 == 0;\n/*")
        self.assertEqual(sh.incoming_t(own), own)

    def test_call_blocks(self):
        # CLRT, BSR, MOV in delay slot, SETT, BSR, NOP, BRA, NOP.
        words = [8, 0xb005, 0xe000, 24, 0xb004, 9, 0xa000, 9]
        data = struct.pack("<8H", *words)
        pc = 0x8000
        ir = "case 0x8010u:\n  r0 = tc_call(0x8010u, &a);\n  r0 = tc_call(0x8014u, &a);"
        self.assertEqual(sh.decode_calls(data, pc), ((0x8010, 0), (0x8014, 1)))
        out = sh.switch_flags(ir, [("8000", "800f")], data, pc)
        self.assertIn("sh4_set_t(0u);\n  r0 = tc_call(0x8010u", out)
        self.assertIn("sh4_set_t(1u);\n  r0 = tc_call(0x8014u", out)
        words[2] = 24
        self.assertFalse(sh.decode_calls(struct.pack("<8H", *words), pc))

    def test_service_loop(self):
        ir = ("for (;;) {\nr2 = 0x8c000024u;\nr0 = rd32(0x8c000024u);\n"
              "if (r0 != 0x1u) {tc_call(r3, &a);} else {tc_call(r4, &a);}\n}")
        self.assertIn("port_tx_spin_poll(r2, rd32(r2), 4u)", sh.service_poll(ir))
        other = ir.replace("tc_call(r3, &a);", "return;")
        self.assertEqual(sh.service_poll(other), other)

    def test_stack(self):
        self.assertEqual(sh.stack_floor("r15 -= 4u; r15 += 0xffffd000u; r15 += 4u;"), 12368)
        self.assertEqual(sh.stack_floor("r15 -= 4u;" * 2200), 0)
        self.assertEqual(sh.stack_floor("r15 -= 4u; /* r15 -= 9999u; */"), 0)

    def test_timer(self):
        ir = "wr8(0xffd80004u, (u8)3u);\nr0 = rd32(0xffd80018u);\nr1 = rd32(0xffd8000cu);"
        result = sh.timer(ir)
        self.assertIn("port_tx_tmu1_before(0xffd80004u, dc_value)", result)
        self.assertIn("r0 = port_tx_tmu1();", result)
        self.assertIn("r1 = rd32(0xffd8000cu);", result)


if __name__ == "__main__":
    unittest.main()
