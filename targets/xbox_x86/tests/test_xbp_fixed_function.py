"""Pixel checks for Xbox fixed-function lighting and mip sampling on D3D11 WARP."""

import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

if sys.platform == "win32":
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "port/tools"))
    import xbp_gpu_oracle as oracle
    import xbp_gpu_scenes as scenes
    from xbp_gpu_records import read_png


@unittest.skipUnless(sys.platform == "win32", "Requires D3D11 WARP")
class FixedFunctionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(prefix="xbp_fixed_")
        cls.addClassCleanup(tmp.cleanup)
        cls.root = Path(tmp.name)
        cls.exe = oracle.build(cls.root / "replay.exe")

    def replay(self, calls, blobs):
        pack = self.root / self._testMethodName
        out = pack / "output"
        oracle.write_pack(pack, calls, blobs)
        rc, err = oracle.replay(self.exe, pack, out)
        self.assertEqual(rc, 0, err)
        return read_png(out / "final.png")

    def test_display_and_visibility(self):
        exe = oracle.build(self.root / "display.exe", entry=Path(__file__).with_name("test_display.c"),
                           entry_includes=("xbp_d3d_gpu.c",))
        for samples in (1, 4):
            with self.subTest(samples=samples):
                subprocess.run([exe, str(samples)], cwd=self.root, check=True, timeout=30,
                               creationflags=subprocess.CREATE_NO_WINDOW)

    def test_stencil_threshold_and_write_mask(self):
        calls, blobs = scenes.start()
        calls += scenes.diffuse_stage()
        rs = scenes.rs
        calls += [rs(0x32C, 1), rs(0x358, 0), rs(0x360, 3), rs(0x378, 0x8507)]
        # Two overlapping, colourless increment draws. Only the intersection
        # reaches two. Ignore the high bits of the dynamic reference.
        for i in range(2):
            scenes.draw_quad(calls, blobs, scenes.VB_DATA + i * 128,
                             scenes.quad(40 + 32*i, 40, 104 + 32*i, 100))
        calls += [rs(0x358, 0x01010101), rs(0x36C, 3), rs(0x364, 0x202),
                  rs(0x368, 0x82), rs(0x378, 0x1E00)]
        scenes.draw_quad(calls, blobs, scenes.VB_DATA + 256, scenes.quad(32, 40, 160, 100))
        calls.append(rs(0x368, 1))
        scenes.draw_quad(calls, blobs, scenes.VB_DATA + 384, scenes.quad(32, 40, 160, 100, 0xFF00FF00))
        image = self.replay(calls, blobs)
        self.assertEqual(image[70, [55, 88, 117, 150], :3].tolist(),
                         [[0, 255, 0], [255, 255, 255], [0, 255, 0], [32, 48, 64]])

    def test_blend_state_eviction(self):
        calls, blobs = scenes.start()
        calls += scenes.diffuse_stage()
        rs = scenes.rs
        # Cycle through more blend combinations than the cache can hold.
        # After eviction, a transparent white particle must stay invisible.
        factors = [0, 1, 0x300, 0x301, 0x302, 0x303, 0x304, 0x305, 0x306, 0x307]
        pairs = [(a, b) for a in factors for b in factors if (a, b) != (0x302, 0x303)]
        pairs.insert(10, (0x302, 0x303))
        for i, (src, dst) in enumerate(pairs[:64] + [(0x302, 0), (0x302, 0x303)]):
            calls += [rs(0x304, int(i != 64)), rs(0x344, src), rs(0x348, dst)]
            x = 96 if i == 65 else 32
            scenes.draw_quad(calls, blobs, scenes.VB_DATA + i * 128, scenes.quad(x, 64, x+32, 96, 0x00FFFFFF))
        image = self.replay(calls, blobs)
        self.assertEqual(image[80, 112, :3].tolist(), [32, 48, 64])

    def test_multiplicative_decals(self):
        calls, blobs = scenes.start(0xFF80C0E0)
        calls += scenes.diffuse_stage()
        for i, (src, dst) in enumerate([(0, 0x300), (0x306, 0)]):
            calls += [scenes.rs(0x304, 1), scenes.rs(0x344, src), scenes.rs(0x348, dst)]
            x = 64 + i * 64
            scenes.draw_quad(calls, blobs, scenes.VB_DATA + i * 128, scenes.quad(x, 64, x+32, 96, 0xFF808080))
        image = self.replay(calls, blobs)
        self.assertEqual(image[80, [80, 144], :3].tolist(), [[64, 96, 112]] * 2)

    def test_fvf_reflection_uses_negative_z_cube_face(self):
        calls, blobs = scenes.start()
        blobs[scenes.TEX] = struct.pack("<6I", 0x40001, scenes.TEX_DATA, 0, 0x03310625, 0, 0)
        blobs[scenes.TEX_DATA] = struct.pack("<I", 0xFFFF0000) * (5*64) + struct.pack("<I", 0xFF00FF00) * 64
        calls += [scenes.tss(0, 12, 2), scenes.tss(0, 14, 2), scenes.tss(0, 28, 0x30000),
                  ("D3DDevice_SetTexture", [0, scenes.TEX])]
        # Raw UV points to +X. Reflecting camera-space +Z through the
        # normal at the centre must sample -Z, even without lighting.
        data = b"".join(struct.pack("<8f", x, y, 0.8, 0, 0, 1, 1, 0)
                        for x, y in [(-.3, .3), (.3, .3), (.3, -.3), (-.3, -.3)])
        scenes.draw_quad(calls, blobs, scenes.VB_DATA, data, 0x112)
        image = self.replay(calls, blobs)
        self.assertEqual(image[240, 320, :3].tolist(), [0, 255, 0])

    def test_table_fog(self):
        calls, blobs = scenes.start()
        calls += scenes.diffuse_stage()
        for state, value in [(92, 1), (93, 3), (94, 0), (95, scenes.f32(2)), (138, 0xFF0000FF)]:
            calls.append(("D3DDevice_SetRenderStateNotInline", [state, value]))
        scenes.draw_quad(calls, blobs, scenes.VB_DATA, scenes.quad(32, 40, 160, 100, 0xFFFF0000))
        image = self.replay(calls, blobs)
        self.assertEqual(image[70, 55, :3].tolist(), [128, 0, 128])

    def test_detail_blend_matches_combiner(self):
        calls, blobs = scenes.font_quad_scene()
        ps = next(args[0] for name, args, *_ in calls if name == "D3DDevice_SetPixelShader")
        words = [0] * 60
        words[:6] = [0xD9301010, 0x18DDDA38, 0xDCD11010, 0xDDD81010, 0xD430DB30, 0xDCDD1010]
        words[34:40] = [0xC9200000, 0x18CDCA38, 0xCCD10000, 0xCDC80000, 0xC420CB20, 0xCCCD0000]
        words[26:32] = words[45:51] = [0xD0, 0xC00, 0x100D0, 0x100D0, 0xC00, 0x100C0]
        words[12], words[53], words[54] = 0x14081731, 0x11106, 0x8421
        blobs[ps] = struct.pack("<63I", 1, 1, ps + 12, *words)
        # Switching the unused mux selection forces the interpreter.
        words[53] ^= 0x100
        blobs[ps + 512] = struct.pack("<63I", 1, 1, ps + 524, *words)
        calls.append(("D3DDevice_SetPixelShader", [ps + 512]))
        scenes.draw_quad(calls, blobs, scenes.VB_DATA + 512, scenes.quad(224, 64, 256, 96, 0xC030E0A0))
        image = self.replay(calls, blobs)
        self.assertTrue((image[64:96, 96:128] == image[64:96, 224:256]).all())

    def test_mip_filters(self):
        calls, blobs = scenes.start()
        # Seven swizzled A8R8G8B8 levels. Each has a single colour.
        blobs[scenes.TEX] = struct.pack("<6I", 0x40001, scenes.TEX_DATA, 0, 0x06670621, 0, 0)
        colors = [0xffff0000, 0xff00ff00, 0xff0000ff] + [0xffffffff] * 4
        blobs[scenes.TEX_DATA] = b"".join(struct.pack("<I", c) * (4096 >> (i * 2)) for i, c in enumerate(colors))
        calls += [scenes.tss(0, 12, 2), scenes.tss(0, 14, 2), ("D3DDevice_SetTexture", [0, scenes.TEX])]
        for mode, width in enumerate((16, 16, 23)):
            x = 80 + mode * 40
            calls.append(scenes.tss(0, 5, mode))
            quad = scenes.quad(x, 64, x + width, 64 + width)
            scenes.draw_quad(calls, blobs, scenes.VB_DATA + 256 * mode, quad)
        image = self.replay(calls, blobs)
        self.assertEqual(image[72, 88, :3].tolist(), [255, 0, 0])
        self.assertEqual(image[72, 128, :3].tolist(), [0, 0, 255])
        # log2(64 / 23) is near 1.48, between green and blue.
        r, g, b = image[72, 168, :3].tolist()
        self.assertEqual(r, 0)
        self.assertAlmostEqual(g, 133, delta=4)
        self.assertAlmostEqual(b, 122, delta=4)

    def test_material_ambient_and_high_light_id(self):
        calls, blobs = scenes.start()
        calls += scenes.diffuse_stage()
        material, light = scenes.CONSTS, scenes.DECL
        blobs[material] = struct.pack("<17f", *([1] * 8 + [0] * 9))
        blobs[light] = struct.pack("<I25f", 3, 0, 1, 0, 1, *([0] * 13), -1, *([0] * 7))
        rs = "D3DDevice_SetRenderStateNotInline"
        calls += [("D3DDevice_SetMaterial", [material]), ("D3DDevice_SetLight", [63, light]), (rs, [115, 0x400000])]
        for i in range(3):
            calls += [("D3DDevice_LightEnable", [63, int(i == 1)]), (rs, [102, int(i != 2)])]
            x = i * 0.5 - 0.75
            corners = [(0, 0.4), (0.4, 0.4), (0.4, -0.4), (0, -0.4)]
            data = b"".join(struct.pack("<6f", x + a, b, 0.5, 0, 0, 1) for a, b in corners)
            scenes.draw_quad(calls, blobs, scenes.VB_DATA + 256 * i, data, 0x12)
        image = self.replay(calls, blobs)
        self.assertEqual(image[220, [144, 304, 464], :3].tolist(),
                         [[64, 0, 0], [64, 255, 0], [255, 255, 255]])

    def test_vertex_material_sources(self):
        calls, blobs = scenes.start()
        calls += scenes.diffuse_stage()
        # Fixed-function declaration with XYZ, normal, COLOR1 and COLOR2.
        blobs[scenes.DECL] = struct.pack("<6I", 0x20000000, 0x40320000, 0x40320002,
                                        0x40400003, 0x40400004, 0xffffffff)
        calls.append(("D3DDevice_CreateVertexShader", [scenes.DECL, 0, scenes.HANDLE, 0]))
        rs = "D3DDevice_SetRenderStateNotInline"
        calls += [(rs, [102, 1]), (rs, [105, 1]), (rs, [111, 0]), (rs, [112, 1]), (rs, [115, 0xff727475])]
        # No lights. The scene ambient multiplies COLOR1, independently of diffuse alpha.
        for i, changes in enumerate(([], [(112, 2)], [(105, 0)], [(105, 1), (112, 1)],
                                     [(112, 0), (115, 0), (113, 2)], [(102, 0)])):
            calls += [(rs, list(pair)) for pair in changes]
            x = -0.95 + i * 0.32
            corners = [(0, 0.4), (0.25, 0.4), (0.25, -0.4), (0, -0.4)]
            data = b"".join(struct.pack("<6fII", x + a, b, 0.5, 0, 0, 1, 0x80194748, 0xff00ffff)
                            for a, b in corners)
            scenes.draw_quad(calls, blobs, scenes.VB_DATA + i * 256, data, 0xd2 if i == 3 else 0x10001)
        image = self.replay(calls, blobs)
        self.assertEqual(image[220, [50, 150, 250, 350, 460, 560], :3].tolist(),
                         [[11, 32, 33], [0, 116, 117], [114, 116, 117],
                          [11, 32, 33], [0, 255, 255], [25, 71, 72]])

    def test_diffuse_source_and_missing_vertex_color(self):
        calls, blobs = scenes.start()
        calls += scenes.diffuse_stage()
        # A white directional light and a red ambient component.
        blobs[scenes.CONSTS] = struct.pack("<17f", 0, 0, 1, 0.25, 1, 0, 0, 1, *([0] * 9))
        blobs[scenes.DECL] = struct.pack("<I25f", 3, 1, 1, 1, 1, *([0] * 4), 0.5, *([0] * 8), -1, *([0] * 7))
        rs = "D3DDevice_SetRenderStateNotInline"
        calls += [("D3DDevice_SetMaterial", [scenes.CONSTS]), ("D3DDevice_SetLight", [0, scenes.DECL]),
                  ("D3DDevice_LightEnable", [0, 1]), (rs, [102, 1]), (rs, [112, 1])]
        for i, source in enumerate((0, 1, 2, 0, 1)):
            calls.append((rs, [111, source]))
            if i == 3:
                calls.append(scenes.tss(0, 14, 32))  # replicate diffuse alpha into RGB
            x = -0.95 + i * 0.4
            data = b"".join(struct.pack("<6fI", x + a, b, 0.5, 0, 0, 1, 0x8000ff00)
                            for a, b in [(0, 0.4), (0.3, 0.4), (0.3, -0.4), (0, -0.4)])
            scenes.draw_quad(calls, blobs, scenes.VB_DATA + i * 256, data, 0x52)
        image = self.replay(calls, blobs)
        self.assertEqual(image[220, [64, 192, 320, 448, 576], :3].tolist(),
                         [[0, 0, 255], [0, 255, 0], [0, 0, 255], [64, 64, 64], [128, 128, 128]])
