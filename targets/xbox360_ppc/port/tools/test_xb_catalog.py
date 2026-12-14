"""Small, image-free checks of the analysis-to-port join.

Nearest existing: full_auto_evidence.py checks one integration's live evidence.
"""
import json
import pathlib
import tempfile
import unittest
from types import SimpleNamespace

import xb_catalog as catalog


class CatalogTests(unittest.TestCase):
    def test_half_open_and_generated_exception(self):
        row = catalog.reconcile({4, 8, 12, 16, 20}, {8, 12, 24}, [(4, 16)], {8, 20, 24})
        self.assertEqual(row["matched"], 1)
        self.assertEqual(row["boundary_only"], ["00000004"])
        self.assertEqual(row["missing"], ["0000000c", "00000010", "00000014"])
        self.assertEqual(row["map_only"], ["00000014"])
        self.assertEqual(row["table_only"], ["0000000c"])
        self.assertEqual(row["extra"], ["00000018"])

    def test_dispatch_integrity(self):
        text = """void xg_82000010(void);
XbFn xb_fn_table[] = {
    {0x82000010u, xg_82000010},
};
const unsigned xb_fn_count = 1;
const XbRange xb_boundary[] = {
    {0x82000000u, 0x82000020u},
};
const unsigned xb_boundary_count = 1;"""
        self.assertEqual(catalog.dispatch(text), ({0x82000010}, [(0x82000000, 0x82000020)]))
        for old, new in [("10u,", "14u,"), ("count = 1", "count = 2"), ("20u}", "00u}")]:
            with self.subTest(old=old), self.assertRaises(ValueError):
                catalog.dispatch(text.replace(old, new))

    def test_supplement_is_explicit_and_image_bound(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / "state").mkdir()
            binary = root / "image.bin"
            binary.write_bytes(bytes(128))
            meta = dict(target="xbox360_ppc", binary_sha256=catalog.digest(binary))
            (root / "project.json").write_text(json.dumps(meta))
            (root / "image.json").write_text(json.dumps(dict(sections=[dict(start=4, end=128, code=True)])))
            rows = [dict(kind="function", addr=str(a)) for a in (4, 8, 10, 14)]
            rows.append(dict(kind="import", addr="20"))
            (root / "state/catalog.json").write_text(json.dumps(dict(functions=rows)))
            ws = SimpleNamespace(binary=binary, bodies={4, 24}, catalog={4: {}}, imports=[])
            kit = SimpleNamespace(ws=ws, wsdir=root, have=lambda: {8}, replaced=lambda a: a == 16)
            self.assertEqual(catalog.pending(kit), [4, 24])
            self.assertEqual(catalog.pending(kit, root), [4, 20, 24])
            ws.imports = [dict(thunk=20)]
            with self.assertRaisesRegex(ValueError, "conflicts"):
                catalog.pending(kit, root)
            binary.write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, "does not match"):
                catalog.pending(kit, root)


if __name__ == "__main__":
    unittest.main()
