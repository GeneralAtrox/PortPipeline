"""Read-only matcher, module ownership, native registration and B2 delivery."""
import hashlib
from pathlib import Path
import struct
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "port/tools"))
import dc_sdk_exact as exact
import dc_sdk_pack as pack
from dc_sdk_signatures import fingerprint, DIGESTS, LABELS, SHAPES
from dc_native_c import NativeC
import sdk_auto

PC = "8c010000"
BASE = int(PC, 16)
SHA = "1" * 64


def image(words, pool):
    img = exact.matcher().xmatch.Image.__new__(exact.matcher().xmatch.Image)
    img.functions = {PC: {"bytes": len(words) * 2}}
    img.data = bytearray(128)
    struct.pack_into("<" + "H" * len(words), img.data, 0, *words)
    for offset, value in pool.items():
        struct.pack_into("<I", img.data, offset, value)
    return img


def setter():
    return image([0xd303, 0x74ff, 0x2342, 11, 0xe000], {16: BASE + 64})


class Signatures(unittest.TestCase):
    def test_database(self):
        self.assertEqual(SHAPES.keys(), DIGESTS.keys())
        self.assertEqual(LABELS.keys(), DIGESTS.keys())
        self.assertEqual(len(set(DIGESTS.values())), len(SHAPES))
        for values in LABELS.values():
            self.assertEqual(len(set(values)), len(values))

    def test_short_store_requires_name(self):
        img = setter()
        self.assertEqual(pack.scan(img, {}), {})
        reg = {PC: {"proto": "u32 kmSetWaitVsyncCount(s32 count)"}}
        self.assertEqual(pack.scan(img, reg)["kamui_pace"][0]["slots"], {"KM_VSYNC_RELOAD": BASE + 64})
        img.data[2] ^= 1
        self.assertEqual(pack.scan(img, reg), {})

    def test_pool_placement_and_address(self):
        img = setter()
        old, _ = fingerprint(img, BASE, 10, ())
        img.data[0] += 1
        struct.pack_into("<I", img.data, 20, BASE + 88)
        self.assertEqual(fingerprint(img, BASE, 10, ()), (old, [BASE + 88]))
        img.data[0] = 255
        self.assertIsNone(fingerprint(img, BASE, 10, ()))

    def test_constants_and_aliases(self):
        img = image([0xd303, 0xd204, 0xc704], {16: BASE, 20: BASE, 24: 32})
        before = fingerprint(img, BASE, 6, ())[0]
        img.data[24] += 1
        self.assertNotEqual(before, fingerprint(img, BASE, 6, ())[0])
        img.data[24] -= 1
        img.data[20] += 4
        self.assertNotEqual(before, fingerprint(img, BASE, 6, ())[0])

    def test_internal_branch_is_not_relocated(self):
        img = image([0xb000, 9, 9, 9], {})
        a = fingerprint(img, BASE, 8, ())[0]
        img.data[0] = 1
        self.assertNotEqual(a, fingerprint(img, BASE, 8, ())[0])
        img.data[0] = 6
        b = fingerprint(img, BASE, 8, ())[0]
        img.data[0] = 8
        self.assertEqual(b, fingerprint(img, BASE, 8, ())[0])


class Registration(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.cfg = dict(dir=self.root, sdk=[], boot_sha256=[SHA])
        self.path = self.root / "native_c"
        self.reg = {PC: {"proto": "u32 kmSetWaitVsyncCount(s32 count)"}}
        self.rows = pack.scan(setter(), self.reg)

    def issue(self, rows, key, blocked=(), bodies=pack.BODIES):
        return pack.materialize(self.path, rows, [key], blocked, SHA, 30, ["kamui1_scene"], bodies)

    def test_registration_and_off(self):
        spec = self.issue(self.rows, "kamui_pace")
        self.assertEqual(spec["tick_rate"]["choices"], [30, 50, 60, 120, 144])
        native = NativeC(self.cfg.copy(), "on")
        self.assertEqual(native.config(), "#define PORT_DC_NATIVE_C 1\n")
        self.assertEqual(native.wire({}, {}, self.reg, set())[0], {PC: "dc_kamui_pace"})
        off = NativeC(self.cfg.copy(), "off")
        self.assertEqual((off.config(), off.functions, off.sources), ("", {}, []))
        self.assertEqual(off.place([], [PC], {}), ([], [PC]))

    def test_scene_required_at_build(self):
        self.issue(self.rows, "kamui_pace")
        native = NativeC(self.cfg.copy(), "on")
        with self.assertRaisesRegex(ValueError, "scene module"):
            sdk_auto.select(dict(self.cfg, sdk_auto=False), None, native, set(), set())
        with self.assertRaisesRegex(ValueError, "kamui2_scene"):
            pack.check_scene(["dc_kamui2_pace"], ["kamui1_scene"])

    def test_refuse_ambiguous_or_missing(self):
        for rows in ([], self.rows["kamui_pace"] * 2):
            with self.assertRaisesRegex(ValueError, "exactly one"):
                self.issue({"kamui_pace": rows}, "kamui_pace")
        self.assertFalse(self.path.exists())

    def test_occupied_aliases(self):
        for cfg in (dict(wrap={"0c010000": "other"}), dict(hardware={"ac010000": "device"}),
                    dict(tx_edits={"edits": {PC: [1]}}), dict(wrap={"00000000": "all"})):
            with self.assertRaisesRegex(ValueError, "occupied"):
                self.issue(self.rows, "kamui_pace", exact.exclusions(dict(self.cfg, **cfg)))
        self.path.mkdir()
        pack.save(self.path / "manifest.json", {"functions": {"ac010000": "old"}})
        self.assertIn(BASE, exact.exclusions(self.cfg))

    def test_b2_drop_in(self):
        for key in ("display_stop", "sofdec_quad"):
            rows = {key: [dict(pc=PC, slots={"DC_SLOT_0": BASE + 4})]}
            self.path = self.root / key
            with self.assertRaisesRegex(ValueError, "pending"):
                self.issue(rows, key, bodies=self.root)
            (self.root / (key + ".c")).write_text(f"u32 dc_{key}(void) {{ return DC_SLOT_0; }}")
            spec = self.issue(rows, key, bodies=self.root)
            self.assertNotIn("tick_rate", spec)
            native = NativeC(self.cfg.copy(), "on", self.path / "manifest.json")
            self.assertEqual(native.functions, {PC: "dc_" + key})
            self.assertEqual(native.config(), "#define PORT_DC_NATIVE_C 1\n")

    def test_machine_placeholder(self):
        entries = {PC: {"proto": "u32 njInitSystem(void)", "machine": "dclib"}}
        pack.bind_prototypes(entries, SimpleNamespace(functions={PC: "dc_ninja_system"}))
        self.assertIn("u32 mode, s32 frame, u32 count", entries[PC]["proto"])
        pack.bind_prototypes(self.reg, SimpleNamespace(functions={PC: "dc_ninja_system"}))
        self.assertIn("kmSetWait", self.reg[PC]["proto"])

    def test_exact_plan_rechecks_native_and_hooks(self):
        entries = {PC: {"proto": "u32 syG2FifoIsEmpty(void)"}}
        hits = {PC: dict(name="syG2FifoIsEmpty")}
        img = setter()
        digest = hashlib.sha256(img.data).hexdigest()
        modules, rows = exact.candidates(self.cfg, entries, hits, set(), set())
        self.assertEqual(modules, ["sy_g2"])
        plan = dict(exact=dict(sha256=digest, modules=modules, functions=rows))
        self.cfg.update(decomp=self.root, sdk_auto=sdk_auto.config(plan, self.root, ValueError))
        reg = SimpleNamespace(functions=entries)
        with patch.object(exact.matcher().xmatch, "Image", return_value=img), \
                patch.object(exact, "match", return_value=hits), patch.object(exact, "library"):
            def select(functions, **kwargs):
                return sdk_auto.select(dict(self.cfg, **kwargs), reg, SimpleNamespace(functions=functions, spec={}), set(), set())
            self.assertEqual(select({}), modules)
            with self.assertRaisesRegex(ValueError, "collides"):
                select({"0c010000": "taken"})
            with self.assertRaisesRegex(ValueError, "collides"):
                select({}, wrap={PC: "taken"})
            img.data[0] ^= 1
            with self.assertRaisesRegex(ValueError, "another executable"):
                select({})


if __name__ == "__main__":
    unittest.main()
