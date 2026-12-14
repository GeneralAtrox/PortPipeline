"""Exercise embedded shader literals and MUL_PREV2s through the evaluator and WARP."""
import struct
import sys
import unittest

import numpy as np

from shader_convert import SCA_EXPR
from shader_decode import container_at
from shader_extra import literal_registers
from xb_shader_ref import FMAX, scalar


class EmbeddedLiteralTests(unittest.TestCase):
    def test_early_xdk_ranges(self):
        # The high-register count excludes the low range. Only the byte size covers both.
        for stage, base, low in [(0, 0x1300, 0), (1, 0x300, 100)]:
            records = struct.pack(">HH8fHH4f", base + 16 * low, 8, *range(8), base + 16 * 255, 4, *range(8, 12))
            table = struct.pack(">6I", 0, 1, 0, 0, 8 + len(records), 0) + records
            header = struct.pack(">4I", 0x102a0e00 | stage, 48 + len(table), 12, 48).ljust(48, b"\0")
            c = container_at(header + table + bytes(12), 0, 0)
            values = list(struct.iter_unpack(">4f", c["prefix"]))
            self.assertEqual(literal_registers(c, values),
                             {low: (0, 1, 2, 3), low + 1: (4, 5, 6, 7), 255: (8, 9, 10, 11)})
            # A truncated record must never consume the following microcode.
            broken = bytearray(header + table + bytes(12))
            struct.pack_into(">I", broken, 4, 48 + len(table) - 4)
            self.assertEqual(container_at(broken, 0, 0)["prefix"], b"")


class LitMultiplyTests(unittest.TestCase):
    rows = [(2, 1, 3, 6), (3, 2, -2, -6), (0, 1, 8, 0),
            (2, 1, -FMAX, -FMAX), (0, 0, 3, -FMAX), (0, -1, 3, -FMAX),
            (1, np.inf, 2, -FMAX), (2, np.nan, 3, -FMAX),
            (0, 1, np.inf, -FMAX), (2, 1, np.nan, -FMAX)]

    def test_reference(self):
        for a, b, ps, result in self.rows:
            self.assertEqual(scalar(4, np.float32(a), np.float32(b), np.float32(ps)), (result, None, False))

    @unittest.skipUnless(sys.platform == "win32", "requires Direct3D 11 WARP")
    def test_hlsl(self):
        from xb_shader_warp import Warp
        device = Warp()
        n, expr = SCA_EXPR[4]
        self.assertEqual(n, 2)
        src = """
cbuffer Input : register(b4) { float4 feed[1024]; };
RWStructuredBuffer<float4> result : register(u0);
float xs(float a, float b) { return (a == 0 || b == 0) ? 0 : a * b; }
[numthreads(1,1,1)] void main(uint3 id : SV_DispatchThreadID) {
    float4 v = feed[id.x * 16];
    float ps = v.z;
    float s = %s;
    result[id.x * 18] = s.xxxx;
}""" % expr.format(a="v.x", b="v.y")
        code, error = device.compile(src)
        self.assertIsNone(error)
        data = np.zeros((len(self.rows), 16, 4), np.float32)
        data[:, 0, :] = self.rows
        out = device.run(code, np.zeros((256, 4), np.float32), bytes(16), data)
        np.testing.assert_array_equal(out[:, 0, 0], data[:, 0, 3])


if __name__ == "__main__":
    unittest.main()
