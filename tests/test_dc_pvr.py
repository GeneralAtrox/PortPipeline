"""Dreamcast CPU probes and a headless WARP readback. No game or window required."""
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "port/tools"))
import atlas_edge_bleed as atlas
import game_config


def probe(*sources, headers=None):
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        (folder / "port_config.h").write_text("#define PORT_IMAGE_BASE 0x8c010000u\n")
        for name, content in (headers or {}).items():
            (folder / name).write_text(content)
        includes = ("port/runtime", "port/runtime/tx", "port/sdk", "port/pvr", "port/base", "targets/dreamcast_sh4/runtime_rd")
        flags = ["/nologo", "/O2", "/W4", "/WX", "/std:c11", "/Gy", "/utf-8", "/DWIN32_LEAN_AND_MEAN", "/I.",
                 *("/I" + str(ROOT / i) for i in includes), *(str(ROOT / src) for src in sources),
                 "/Feprobe.exe", "/link", "/OPT:REF", "/WX"]
        cc = os.environ.get("DC_PROBE_CC", "cl")
        args = os.environ.get("DC_PROBE_VCVARS_ARGS", "")
        build = f'cmd /d /s /c ""{game_config.vcvars32()}" {args} >nul && {cc} {subprocess.list2cmdline(flags)}"'
        r = subprocess.run(build, cwd=folder, capture_output=True, text=True, timeout=120)
        if r.returncode:
            raise AssertionError(r.stdout + r.stderr)
        r = subprocess.run([folder / "probe.exe"], cwd=folder, capture_output=True, text=True, timeout=10)
        if r.returncode == 77:
            raise unittest.SkipTest("headless WARP device unavailable")
        if r.returncode:
            raise AssertionError(r.stdout + r.stderr)


class PvrTests(unittest.TestCase):
    @unittest.skipUnless(game_config.vcvars32(), "requires MSVC x86")
    def test_mip_bounds(self):
        probe("port/pvr/pvr_uv_clamp.c", "tests/test_dc_pvr_uv.c")

    @unittest.skipUnless(game_config.vcvars32(), "requires MSVC x86")
    def test_offscreen_target(self):
        probe("port/pvr/pvr_rtt.c", "port/pvr/pvr_rtt_draw.c", "tests/test_dc_pvr_target.c")

    def test_texture_binding(self):
        import sdk_auto
        import libwrite

        cfg = dict(sdk=[], kamui1={"list_word": "8c010000"})
        names = {"kmSetSystemConfiguration", "kmRender", "kmFlipFrameBuffer", "kmRenderTexture"}
        sdk_auto.extend(cfg, names, set(), log=lambda _: None)
        self.assertIn("kamui1_scene", [m.stem for m in cfg["sdk"]])
        row = {"machine": "dclib", "proto": "u32 kmRenderTexture(void)"}
        sdk_auto.bind_disc_ranges(cfg, SimpleNamespace(functions={"example": row}))
        self.assertEqual(row["proto"], "KMSTATUS kmRenderTexture(KMSURFACEDESC *surface)")
        self.assertEqual(libwrite.kit_protos()["kmRenderTexture"], row["proto"])

    @unittest.skipUnless(game_config.vcvars32(), "requires MSVC x86")
    def test_texture_render(self):
        game = ('#include "rd_rt.h"\n#include "sdk_types.h"\n#include <string.h>\n'
                '#define PORT_SQ_QUEUE_ONLY 1\nKMSTATUS kmRender(void);\n'
                'KMSTATUS kmRenderTexture(KMSURFACEDESC *surface);\n')
        probe("port/sdk/kamui1_scene.c", "port/sdk/kamui_ta.c", "port/pvr/pvr_rtt.c",
              "tests/test_dc_pvr_rtt.c", headers={"game.h": game})

    def test_vq_atlas(self):
        # 256-square 1555 VQ, nine levels. Only the largest level selects code 1.
        mem = bytearray(32768)
        struct.pack_into("<4H", mem, 8, 0xfc00, 0x83e0, 0x801f, 0xffff)
        mem[2048 + 5462] = 1
        tcw = 3 << 30

        def scan(mode=1, d=4, scale=4):
            tsp = (mode << 13) | (d << 8) | (5 << 3) | 5
            stream = struct.pack("<8I", (4 << 29) | 10, 7 << 29, tsp, tcw, 0, 0, 0, 0)
            for x, y in ((0, 0), (1, 0), (0, 1), (1, 1)):
                stream += struct.pack("<I5f2I", (7 << 29) | (x * y << 28), x * 8, y * 8, 1.,
                                      (2 + 16 * x) / 256, 16 * y / 256, 0xffffffff, 0)
            pack = SimpleNamespace(vram=mem, passes=[(0, 0, (stream, b"", b"", b"", b""))])
            return atlas.scan(pack, scale)

        draw, = scan()
        self.assertEqual(draw.texels[:2, :2].tolist(), [[[1, 0, 0, 1], [0, 0, 1, 1]],
                                                        [[0, 1, 0, 1], [1, 1, 1, 1]]])
        self.assertEqual(draw.risks[0][1:3], (0, 0))
        self.assertFalse(scan(d=8))
        self.assertFalse(scan(scale=2))
        for mode in (0, 2, 3):
            self.assertFalse(scan(mode))
