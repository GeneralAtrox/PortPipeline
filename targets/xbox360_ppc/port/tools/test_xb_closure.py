"""Synthetic dispatch graphs for Xenon pre-build validation."""
import json
import os
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import xb_closure


class DirectCalls(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.cache = self.root / "cache/calls.json"

    def unit(self, pc, text):
        (self.root / f"fn_{pc:08x}.c").write_text(text)

    def check(self, have):
        xb_closure.validate(self.root, have, {0x50}, lambda a: 0x30 <= a < 0x40, self.root, self.cache)

    def test_emitted_calls_and_incremental_changes(self):
        self.unit(4, "r3=tc_call(0x00000008u,&a); tc_call(r4,&a);")
        self.unit(8, "tc_callf(0x0000000cu, &a); tc_call(0x30u,&a); tc_call(0x50u,&a);")
        self.unit(0x30, "tc_call(0x90u,&a);")
        self.unit(12, "tc_call(0x04u,&a);")
        self.check({4, 8, 12, 0x30})
        # The source can still exist when an export drops its dispatch slot.
        with self.assertRaisesRegex(ValueError, "0x0000000c called by 0x00000008"):
            self.check({4, 8, 0x30})
        self.unit(8, "tc_call(0x40u,&a);tc_callf(0x000000ACu,&a);")
        with self.assertRaisesRegex(ValueError, r"(?s)2 missing.*0x00000040.*0x000000ac"):
            self.check({4, 8, 12})

    def test_nonreturning_end_is_not_a_function(self):
        calls = [(4, [12, 16]), (8, [12])]
        catalog = {4: {"size": 8}}
        def missing():
            return xb_closure.missing_calls(calls, {4, 8}, set(), lambda _: False, catalog)
        self.assertEqual(missing(), {16: 4})
        catalog[4]["tail_calls"] = ["0000000c"]
        self.assertEqual(missing(), {12: 4, 16: 4})
        catalog[4]["tail_calls"] = []
        catalog[12] = {"size": 4}
        self.assertEqual(missing(), {12: 4, 16: 4})

    def test_archive_uses_linked_table(self):
        gen = self.root / "gen"
        gen.mkdir()
        (gen / "tables.c").write_text("""void xg_81000004(void);
XbFn xb_fn_table[] = {
    {0x81000004u, xg_81000004},
};
const unsigned xb_fn_count = 1;
const XbRange xb_boundary[] = {
    {0x81000010u, 0x81000020u},
};
const unsigned xb_boundary_count = 1;
const XbImp xb_imp_table[] = {
    {0x81000024u, 0, 7},
};""")
        src = gen / "fn_81000004.c"
        src.write_text("tc_call(0x81000010u,&a);tc_call(0x81000024u,&a);")
        xb_closure.validate_archive(self.root, self.root, self.cache)
        (gen / "fn_81000008.c").write_text("return;")
        src.write_text("tc_call(0x81000008u,&a);")
        with self.assertRaisesRegex(ValueError, "0x81000008 called by 0x81000004"):
            xb_closure.validate_archive(self.root, self.root, self.cache)

    def test_kept_and_build_order(self):
        (self.root / "project.json").write_text('{"target":"xbox360_ppc","ghidra_name":"synthetic"}')
        with patch.dict(os.environ, DECOMP_PROJECT=str(self.root)):
            import gen_xbox
        (self.root / "kept.json").write_text(json.dumps([["8", "c", "leaf"]]))
        (self.root / "boundary.json").write_text(json.dumps([["8", "10", "library"]]))
        kit = gen_xbox.Kit(self.root, self.root / "build", self.root)
        kit.ws = SimpleNamespace(bodies={4: [(4, 8)]}, imports=[])
        (kit.gen / "fn_00000004.c").write_text("tc_call(0x8u,&a);")

        def translate(pc):
            self.assertEqual(pc, 8)
            (kit.gen / "fn_00000008.c").write_text("tc_call(0x14u,&a);")

        with patch.object(kit, "translate", translate), patch.object(kit, "cfg_env") as compiler:
            ok, errors, compiled = kit.build()
            compiler.assert_not_called()
        self.assertFalse(ok)
        self.assertEqual(compiled, 0)
        self.assertIn("0x00000014 called by 0x00000008", errors[0])
        self.assertFalse((kit.gen / "tables.c").exists())
