"""Dolphin SDK naming and ordinary native_c delivery with a synthetic DOL."""
import hashlib
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest

GC = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(GC / "port/tools"), str(GC.parents[1] / "port/tools")]
import gc_sdk as sdk
import gc_musyx_slot as slot
from gc_native_c import NativeC

PC = 0x80004000
WORDS = (0x3c608030, 0x38631234, 0x808d0040, 0x48040001, 0x41820004, 0x4e800020)
CODE = struct.pack(">6I", *WORDS)


def dol(data):
    header = bytearray(256)
    for offset, value in [(0, 256), (72, PC), (144, len(data))]:
        struct.pack_into(">I", header, offset, value)
    return header + data


class Names(unittest.TestCase):
    def test_relocation(self):
        other = struct.pack(">6I", 0x3c608040, 0x38634321, 0x808d4810, 0x4bffee01, *WORDS[4:])
        self.assertEqual(sdk.signature(CODE), sdk.signature(other))
        for index, bit in [(0, 1 << 21), (1, 1 << 21), (2, 1 << 21), (3, 1), (4, 4), (5, 1)]:
            words = list(WORDS)
            words[index] ^= bit
            self.assertNotEqual(sdk.signature(CODE), sdk.signature(struct.pack(">6I", *words)))
        with self.assertRaises(ValueError):
            sdk.body(dol(CODE)[:-1], sdk.dol_sections(dol(CODE)), PC, len(CODE))
        with self.assertRaises(ValueError):
            sdk.signature(CODE[:16])

    def test_catalog(self):
        names = ["PSMTXMultVec", "__GXSetDirtyState", "AXAcquireVoice", "OSGetTime", "DVDReadAsync"]
        rows = [dict(address=f"{PC + i*24:08x}", size=24, name=n) for i, n in enumerate(names)]
        image = dol(b"".join(struct.pack(">I", 0x38000000 + i) + CODE[4:] for i in range(5)))
        catalog = {"functions": [dict(addr=r["address"], bytes=24) for r in rows]}
        refs = sdk.seed(image, rows)
        result = sdk.match(image, catalog, refs, {PC})
        self.assertEqual([r["name"] for r in result["matched"]], names[1:])
        self.assertEqual(result["collisions"][0]["name"], names[0])
        self.assertEqual(result["families"]["AX"], 1)
        both = sdk.match(image, catalog, refs + [dict(refs[0], name="MTXOther")])
        self.assertEqual(len(both["ambiguous"]), 1)
        ambiguous = sdk.match(dol(CODE * 5), catalog, [sdk.record("GXInit", CODE)])
        self.assertEqual(ambiguous["matched"], [])
        self.assertEqual(len(ambiguous["ambiguous"][0]["addresses"]), 5)


class Musyx(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.game = Path(tmp.name)
        self.root = self.game / "native_c"
        (self.root / "sdk").mkdir(parents=True)
        self.game_json = self.game / "game.json"
        self.game_json.write_text('{"id":"test", "musyx":"run"}')
        self.dol = self.game / "main.dol"
        self.dol.write_bytes(dol(CODE))
        self.slot = dict(pc=PC, game_id="test", signature=sdk.signature(CODE), size=24,
                         sha256=hashlib.sha256(self.dol.read_bytes()).hexdigest())
        self.manifest = self.root / "manifest.json"
        self.manifest.write_text('{"functions":{"80005000":"existing"}}')
        (self.root / "existing.c").write_text("void existing(void) {}\n")
        self.unit = self.root / "sdk/sample.c"
        self.unit.write_text('#include "gc_port.h"\nvoid sample(const TcArgs *a, GcRet *o) { (void)a; o->kind = 0; }\n')

    def prepare(self, **edits):
        digest = hashlib.sha256(self.unit.read_bytes()).hexdigest()
        return slot.prepare(self.game, self.dol, self.unit, digest, "sample", slot=dict(self.slot, **edits))

    def test_registration(self):
        original = NativeC(self.game, "on", "test", self.dol)
        self.assertNotIn(PC, original.functions)
        spec = self.prepare()
        self.manifest.write_text(json.dumps(spec))
        active = NativeC(self.game, "on", "test", self.dol)
        self.assertEqual(active.symbol(PC), "sample")
        self.assertEqual(active.symbol(0x80005000), "existing")
        self.assertNotEqual(original.digest, active.digest)
        self.assertEqual(active.hook_count + active.patch_count, 0)
        self.assertEqual(active.place([], {PC, 0x80005000}, {}, {}), [PC, 0x80005000])
        self.assertEqual(NativeC(self.game, "off", "test", self.dol).functions, {})
        with self.assertRaisesRegex(ValueError, "collision"):
            self.prepare()
        with self.assertRaisesRegex(ValueError, "collision"):
            active.check_hooks([PC])
        if sys.platform == "win32":
            import build_native
            units = active.units(self.game, GC / "port/runtime", {})
            args = ["/nologo", "/c", "/std:c11", "/W4", "/WX", "/O2", "/utf-8", "/Fo" + str(self.game) + "/",
                    "/I" + str(GC / "runtime"), "/I" + str(GC / "port/runtime"), *map(str, units)]
            ok, output = build_native.cl_step(build_native.vcvars64(64), "slot", args, self.game, 90)
            self.assertTrue(ok, "\n".join(output))

    def test_rejections(self):
        with self.assertRaisesRegex(ValueError, "signature"):
            self.prepare(signature="0"*64)
        with self.assertRaisesRegex(ValueError, "DOL"):
            self.prepare(sha256="0"*64)
        with self.assertRaisesRegex(ValueError, "digest"):
            slot.prepare(self.game, self.dol, self.unit, "bad", "sample", slot=self.slot)
        self.game_json.write_text('{"id":"test","musyx":"run","hooks":["80004000"]}')
        with self.assertRaisesRegex(ValueError, "collision"):
            self.prepare()
        self.game_json.write_text('{"id":"test","musyx":"run"}')
        self.unit.write_text(self.unit.read_text() + "patch_code(0x80006000, 1);\n")
        with self.assertRaisesRegex(ValueError, "zero hooks"):
            self.prepare()
