"""Game-free checks for sat_sdk_pack. The native loader has its own link test."""
from dataclasses import replace
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "port/tools"))
import gen_saturn
import sat_sdk_pack as pack
import sat_sdk_signatures as sig

BASE = 0x06000000


def synthetic(name, family, op):
    # One RAM reference, one constant and a delayed return.
    data = bytes.fromhex(f"d101 {op} 000b 0009 06012000")
    entry = sig.Entry(name, family, ((0, 8),), hashlib.sha256(data[:8]).hexdigest()[:8], "")
    return replace(entry, digest=entry.fingerprint(data, 0, BASE)[0]), data


class Signatures(unittest.TestCase):
    def test_mask(self):
        for family in ("SGL", "GFS", "STM", "CDC", "PCM", "ADX", "Cinepak"):
            entry, data = synthetic("test", family, "e102")
            relocated = data[:8] + bytes.fromhex("26030000")
            hit, = sig.scan_entries(relocated, BASE + 32, [entry])
            self.assertEqual((hit["family"], hit["slots"]), (family, ["26030000"]))
            for bad in (data[:-1], data[:8] + bytes(4), data.replace(b"\xe1", b"\xe2"), b"x" + data):
                self.assertFalse(list(sig.scan_entries(bad, BASE, [entry])))

    def test_internal_and_alias(self):
        e = sig.Entry("test", "ADX", ((0, 8),), "", "")
        data = bytes.fromhex("d101 d202 000b 0009 06000004 06000004")
        digest, slots = e.fingerprint(data, 0, BASE)
        self.assertFalse(slots)
        self.assertEqual(e.fingerprint(data.replace(b"\x04", b"\x24"), 0, BASE + 32)[0], digest)
        same = data.replace(b"\x04", b"\x44")
        diff = same[:-1] + b"\x48"
        self.assertNotEqual(e.fingerprint(same, 0, BASE)[0], e.fingerprint(diff, 0, BASE)[0])

    def test_flirt(self):
        lib = sig.sgl_flirt
        for name in ("slPutPolygon", "GFS_Open", "STM_Init", "CDC_Read", "PCM_Play"):
            module = lib.Module(2, lib.crc16(b"ab"), 6, [(name, 0, False)], [(0, 42)], [])
            node = lib.Node([], [module], 2, [False, True], [1, 0])
            idx = [("release", {None: [node]})]
            hit, = sig.names(b"\1\2ab*x", BASE, idx)
            self.assertEqual(hit["name"], name)
            self.assertFalse(list(sig.names(b"\1\2ac*x", BASE, idx)))
            self.assertFalse(list(sig.names(b"\1\2ab-x", BASE, idx)))


class Cinepak(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.port = self.root / "test" / "port"
        self.port.mkdir(parents=True)
        self.roster = {"games": [dict(folder="test", console="SegaSaturn", hooked_addresses=[])]}
        play, a = synthetic("cinepak_play", "Cinepak", "e101")
        reset, b = synthetic("cinepak_reset", "Cinepak", "e102")
        self.data = a.ljust(0x94, b"\0") + b
        self.sha = pack.native.sha(self.data)
        self.game = dict(saturn=dict(image="image.bin", image_base=hex(BASE), image_sha256=self.sha,
                                     image_files=[["/program", hex(BASE)]], entry=hex(BASE), entry_sp="0x060ff000"))
        (self.port / "image.bin").write_bytes(self.data)
        (self.port / "game.json").write_text(json.dumps(self.game))
        self.bodies = self.root / "bodies"
        self.bodies.mkdir()
        self.out = self.root / "out"
        self.out.mkdir()
        self.entries = [play, reset]

    def rows(self):
        owners = pack.occupied(self.port, self.game, self.roster)
        with patch.object(pack, "CATALOG", self.entries):
            return pack.audit({"boot": (BASE, self.data)}, owners, [])

    def bodies_for_test(self):
        evidence = {}
        for e in self.entries:
            source = ('#include "sat.h"\n' + f"u32 sat_{e.name}(u32 a,u32 b,u32 c,u32 d)\n"
                      "{ return a+b+c+d+SAT_" + e.name.upper() + "_SLOT_0; }\n").encode()
            (self.bodies / (e.name + ".c")).write_bytes(source)
            evidence[e.name] = dict(provider="DecompilePipeline", verified=True, source_sha256=pack.native.sha(source),
                                    signature=e.digest, tier="master:awake")
        (self.bodies / "verified.json").write_text(json.dumps(evidence))

    def test_missing_ambiguous_or_wrong_layout(self):
        a, b = self.rows()
        for bad in ([a], [a, b, b], [a, dict(b, pc="06000092")], [a, dict(b, image="other")]):
            with self.assertRaises(ValueError):
                pack.select(bad)

    def test_roster_and_hooks(self):
        self.roster["games"][0]["hooked_addresses"] = ["0x26000000"]
        with self.assertRaisesRegex(ValueError, "occupied"):
            pack.select(self.rows())
        self.roster["games"][0]["hooked_addresses"] = []
        self.game["saturn"]["movie"] = {"reset_call": "0x6000094"}
        with self.assertRaisesRegex(ValueError, "occupied"):
            pack.select(self.rows())
        del self.game["saturn"]["movie"]
        (self.port / "game.c").write_text("void f(void) { if (fn == 0x06000094u) return; }")
        with self.assertRaisesRegex(ValueError, "occupied"):
            pack.select(self.rows())

    def test_native_c(self):
        folder = self.port / "native_c"
        folder.mkdir()
        (folder / "body.c").write_text("/* fixture */")
        (folder / "manifest.json").write_text(json.dumps(dict(functions={"06000000@A": "owned"})))
        with self.assertRaisesRegex(ValueError, "occupied"):
            pack.select(self.rows())

    def test_missing_and_changed_proof(self):
        with self.assertRaises(FileNotFoundError):
            pack.stage(self.out, self.rows(), self.sha, self.bodies)
        self.bodies_for_test()
        (self.bodies / "cinepak_reset.c").write_text("/* stale */")
        with self.assertRaisesRegex(ValueError, "stale"):
            pack.stage(self.out, self.rows(), self.sha, self.bodies)
        self.assertFalse((self.out / "native_c").exists())

    def test_drop_in(self):
        self.bodies_for_test()
        pack.stage(self.out, self.rows(), self.sha, self.bodies)
        tx = self.root / "tx"
        tx.mkdir()
        for addr in ("06000000", "06000094"):
            (tx / (addr + ".c")).write_text(f"u32 fn_{addr}(u32 a,u32 b,u32 c,u32 d) {{ return a+b+c+d; }}\n")
        path = self.out / "native_c/manifest.json"
        args = ["--game", str(self.port / "game.json"), "--tx", str(tx)]
        gen = self.root / "gen"

        def generate(*options):
            gen_saturn.main([*args, "--out", str(gen), *options])
            return {p.name: p.read_bytes() for p in gen.iterdir() if p.is_file()}

        baseline = generate()
        on = generate("--native-c-manifest", str(path), "--native-c", "on")
        for key in pack.PAIR:
            self.assertIn(("sat_" + key).encode(), on["sat_table.c"])
        for key in (b"HOOK", b"PATCH"):
            self.assertIn(b"#define SAT_" + key + b"_COUNT 0", on["sat_game.h"])
        sources, flags = pack.native.build_inputs(gen, "on", path, [])
        if shutil.which("cl"):
            inc = [ROOT / "port/saturn", ROOT / "port/base", ROOT / "targets/saturn_sh2/runtime", gen]
            subprocess.run(["cl", "/nologo", "/W4", "/WX", "/O2", "/c", *flags, *["/I" + str(p) for p in inc],
                            *sources, gen / "sat_table.c"], cwd=self.root, check=True)
        self.assertEqual(generate("--native-c-manifest", str(path), "--native-c", "off"), baseline)


if __name__ == "__main__":
    unittest.main()
