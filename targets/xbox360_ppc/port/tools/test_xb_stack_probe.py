"""XDK stack probes preserve the argument registers and the caller's r12."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "translator"))
from xenontranslate.image import XexImage
from xenontranslate.translate import LiftControl

PROBE = bytes.fromhex("7d6c00d0 380b0fff 7c006671 4c810020 7c2b0b78 "
                      "7c0903a6 840bf000 4200fffc 4e800020")


class StackProbeTests(unittest.TestCase):
    def probe(self, code):
        flow = LiftControl()
        flow.dol = XexImage(code, 0x87FF8000, port=True)
        return flow.stack_probe(0x87FF8000)

    def test_direct_and_dll_thunk(self):
        self.assertTrue(self.probe(PROBE))
        # lis r11,0x8800 then addi r11,r11,-0x7ff0 crosses a 64 KiB boundary.
        island = bytes.fromhex("3d608800 396b8010 7d6903a6 4e800420")
        self.assertTrue(self.probe(island + PROBE))
        self.assertFalse(self.probe(island + PROBE[:-4]))
        self.assertFalse(self.probe(island[:12] + bytes(4) + PROBE))

    def test_other_leaf_and_ordinary_call(self):
        self.assertFalse(self.probe(PROBE[:24] + bytes(4) + PROBE[28:]))
        self.assertFalse(self.probe(bytes(4)))

    def test_leaf_registers_through_branch_island(self):
        from xenontranslate.translate import Facts, Signature, translate_function
        # bl thunk then lwz r3,12(r4). The final blr is in the leaf.
        code = bytes.fromhex("48000011 8064000c 4e800020 60000000 "
                             "3d600000 396b1020 7d6903a6 4e800420 4e800020")
        image = XexImage(code, 0x1000, [(0x1000, 0x1024, True)], port=True)
        sig = Signature.generic_for(0x1000)
        sig.keeps = {0x1020: {"r4"}}
        src, _ = translate_function(image, 0x1000, sig, Facts(port=True),
                                    [(0x1000, 0x100c)], returns={0x1000: "r"})
        self.assertIn("arg_r4", src.split("tc_call(")[-1])
        self.assertNotIn("rd32(0xcu)", src)
