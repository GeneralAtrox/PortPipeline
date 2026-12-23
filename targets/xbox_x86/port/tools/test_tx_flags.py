"""Unit tests for xbp_compile.py tx_flags_digest and check_tx_flags (gentle migration + invalidation on change).
Nearest existing: port/tools/tests - pure-Python unittest checks with mocked temp files.
"""
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import xbp_compile  # noqa: E402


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


if __name__ == "__main__":
    unittest.main()
