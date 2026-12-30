"""Image-free relocation, reservation, and differential checks."""
from pathlib import Path
import json
import shutil
import struct
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from test_xb_leaf_abi import run_c
import xb_native_c
import xb_nativise
import xb_xdk
import xb_xdk_boundary
from xb_xdk_match import Catalogue, body_digest, digest, mask

PC = 0x81000000
BODY = """f64 fn_81000000(f64 arg_f1)
{
    return ppc_fsqrt(arg_f1);
}"""
CODE = struct.pack(">5I", 0x7d8802a6, 0x48000ffd, 0x9421ff50, 0x4bfffff4, 0x4e800020)


def row(kind="sqrt"):
    return kind, CODE[:16].hex(), len(CODE), digest(mask(CODE, len(CODE))), body_digest(BODY)


class Tier1B(unittest.TestCase):
    def test_branch_mask(self):
        table = Catalogue([row()])
        moved = CODE[:4] + bytes.fromhex("4bff0001") + CODE[8:]
        self.assertEqual(table.lookup(moved, 0), {body_digest(BODY): "sqrt"})
        for i in range(len(CODE)*8):
            b = bytearray(CODE)
            b[i//8] ^= 1 << (7 - i%8)
            if not 38 <= i < 62:
                self.assertFalse(table.lookup(bytes(b), 0), i)
        self.assertFalse(table.lookup(CODE[:-1], 0))
        self.assertFalse(table.lookup(CODE[:4]+bytes.fromhex("48000005")+CODE[8:], 0))
        with self.assertRaisesRegex(ValueError, "ambiguous"):
            Catalogue([row(), row("floor")])
        calls = "tc_call(0x82010008u, &a); rd32(0x82020000u);"
        self.assertEqual(body_digest(calls), body_digest(calls.replace("010008", "011008")))
        self.assertNotEqual(body_digest(calls), body_digest(calls.replace("020000", "021000")))

    def test_linked_data_pair(self):
        code = struct.pack(">5I", 0x3d608200, 0xd8210010, 0xd8410018, 0x396b1111, 0x4e800020)
        canonical = mask(code, len(code), (0, 12))
        table = Catalogue([("atan2", canonical[:16].hex(), len(code), digest(canonical), "verified")])
        moved = bytearray(code)
        moved[3] ^= 1
        moved[14] ^= 1
        self.assertEqual(table.lookup(moved, 0), {"verified": "atan2"})
        moved[13] ^= 1
        self.assertFalse(table.lookup(moved, 0))

    def test_owner_exclusion_and_toggle(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(xb_xdk, "MASKED", Catalogue([row()])):
            root = Path(tmp)
            (root / "image.bin").write_bytes(CODE)
            (root / "image.json").write_text(json.dumps({"load_address": PC}))
            (root / "gen").mkdir()
            src = root / "gen/fn_81000000.c"
            src.write_text(BODY + "\n\n")
            def generated(occupied, option="on"):
                passes = xb_nativise.with_xdk((), option)
                return xb_nativise.optimised_sources([src], root, passes, {PC: 1}, set(), root, occupied)[0]
            self.assertIn("return sqrt(", generated(set()).read_text())
            (root / "native.json").write_text(json.dumps({f"{PC:x}": "legacy"}))
            nc = xb_native_c.NativeC(root, "0"*64)
            nc.identity(root)
            self.assertNotIn("return sqrt(", generated(nc.occupied).read_text())
            (root / "native.json").unlink()
            (root / "native_c").mkdir()
            (root / "native_c/manifest.json").write_text(json.dumps({"functions": {f"{PC:x}": "held"}}))
            nc = xb_native_c.NativeC(root, "0"*64, "off")
            nc.identity(root)
            self.assertNotIn("return sqrt(", generated(nc.occupied).read_text())
            self.assertEqual(generated(set(), "off"), src)
            src.write_text(BODY.replace("ppc_fsqrt", "different") + "\n\n")
            self.assertNotIn("return sqrt(", generated(set()).read_text())

    def test_library_boundary(self):
        target = xb_xdk_boundary
        with tempfile.TemporaryDirectory() as tmp, patch.object(target, "CLIP", [row("clip")]), \
                patch.object(target, "CATALOGUE", Catalogue([row("clip")])):
            root = Path(tmp)
            (root / "image.bin").write_bytes(CODE*2)
            kit = SimpleNamespace(wsdir=root, game=root, nativise=("xdk_hle",),
                                  nc=xb_native_c.NativeC(root, "0"*64),
                                  boundary=[(PC, PC + len(CODE), "test")])
            kit.nc.identity(root)
            def enabled():
                return "0x81000000u" in target.declaration(kit, PC)
            self.assertTrue(enabled())
            kit.nc.occupied.add(PC)
            self.assertFalse(enabled())
            kit.nc.occupied.clear()
            f = root / "old.c"
            f.write_text("if (target != 0x81000000u) return 0;")
            self.assertFalse(enabled())
            f.unlink()
            kit.boundary = [(PC, PC+2*len(CODE), "test")]
            self.assertFalse(enabled())
            kit.boundary = [(PC, PC+len(CODE)-1, "test")]
            self.assertFalse(enabled())
            kit.boundary = [(PC, PC+len(CODE), "test")]
            kit.nativise = ()
            self.assertFalse(enabled())

    @unittest.skipUnless(shutil.which("cl"), "needs x64 VS")
    def test_kernels(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(__file__).with_suffix(".c").resolve()
            run_c(Path(tmp), [source, source.parents[2] / "runtime/tc_ppc.c"], simd=True)


if __name__ == "__main__":
    unittest.main()
