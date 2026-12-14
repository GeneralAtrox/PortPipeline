"""GET_GRADIENTS does not sample a resource and reads both source lanes at once."""
import struct
import unittest

from shader_cuse import xg_fetch_semantics
from shader_decode import Unsupported, container_at
from shader_program import ShaderProgram


def convert(stage, src, dst, lanes, outputs):
    shader = ShaderProgram.__new__(ShaderProgram)
    shader.c = {"kind": stage}
    shader.kind = stage
    uv = lanes[0] | lanes[1] << 2
    instruction = 18 | (src << 5) | (dst << 12) | (31 << 20) | (uv << 26)
    mask = sum(sw << (i * 3) for i, sw in enumerate(outputs))
    shader.steps = [("fetch", (instruction, mask, 0), {"op": 1, "idx": 0})]
    lines, regs = shader.convert()
    return shader, "".join(lines), regs


class RegistrationTests(unittest.TestCase):
    def test_export_vertex_input_records(self):
        # One prefix word in the instruction stream, one word before two
        # patch records. A repeated fetch reads the same semantic twice.
        blob = bytearray(160)
        struct.pack_into(">III", blob, 0, 0x102A1111, 112, 48)
        struct.pack_into(">I", blob, 24, 48)
        struct.pack_into(">II", blob, 48, 12, 36)
        struct.pack_into(">II", blob, 72, 1, 2)
        struct.pack_into(">II", blob, 88, 0x105001, 0x035002)
        info = container_at(blob, 0, 0)
        self.assertEqual(info["kind"], "vs")
        self.assertEqual(xg_fetch_semantics(info, [36, 24, 24, 12]), [0x35, 5, 5, 0x100])
        struct.pack_into(">I", blob, 76, 100)
        self.assertEqual(xg_fetch_semantics(container_at(blob, 0, 0), [12]), [])


class GradientTests(unittest.TestCase):
    def test_read_before_write(self):
        shader, code, regs = convert("ps", 4, 4, (2, 0), (0, 1, 2, 3))
        self.assertEqual(regs, [4])
        self.assertEqual(shader.n_interp_in, 5)
        self.assertEqual(shader.samplers, [])
        self.assertIn("float4(ddx_coarse(r4.zx), ddy_coarse(r4.zx)).xzyw", code)
        self.assertIn("r4.x = t.x; r4.y = t.y; r4.z = t.z; r4.w = t.w;", code)

    def test_preserved_lane_and_constants(self):
        shader, code, regs = convert("ps", 2, 7, (0, 1), (3, 7, 5, 4))
        self.assertEqual(regs, [2, 7])
        self.assertEqual(shader.n_interp_in, 3)
        self.assertNotIn("r7.y", code)
        self.assertIn("r7.x = t.w; r7.z = 1.0; r7.w = 0.0;", code)

    def test_no_derivatives_in_vertex_stage(self):
        with self.assertRaisesRegex(Unsupported, "GET_GRADIENTS"):
            convert("vs", 0, 1, (0, 1), (0, 1, 2, 3))


class ExportMaskTests(unittest.TestCase):
    def convert(self, vmask, smask, relative):
        shader = ShaderProgram.__new__(ShaderProgram)
        shader.c = {"kind": "vs"}
        shader.kind = "vs"
        shader.literal_regs = {}
        # Export position from a vector ADD with scalar RETAIN_PREV.
        w0 = 62 | (relative << 14) | (1 << 15) | (vmask << 16) | (smask << 20) | (50 << 26)
        shader.steps = [("alu", (w0, 0, 7 << 29), {"op": 1, "idx": 0})]
        return "".join(shader.convert()[0])

    def test_terrain_position(self):
        hlsl = self.convert(13, 12, 1)
        self.assertIn("o.pos.x = vr.x;", hlsl)
        self.assertIn("o.pos.zw = 1.0;", hlsl)
        self.assertIn("o.pos.y = 0.0;", hlsl)

    def test_unselected_lanes_preserved(self):
        hlsl = self.convert(9, 8, 0)
        self.assertIn("o.pos.w = 1.0;", hlsl)
        self.assertNotIn("o.pos.yz =", hlsl)


if __name__ == "__main__":
    unittest.main()
