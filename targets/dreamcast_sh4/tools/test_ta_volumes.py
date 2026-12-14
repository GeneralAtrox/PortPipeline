"""Check the two-block Dreamcast TA layouts and DCTA v2 against WARP.

Run via python -m unittest targets.dreamcast_sh4.tools.test_ta_volumes.
Nearest existing: tests/test_dc_gpu_oracle.py covers single-volume DCTA v1.
"""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

import numpy as np

from . import dc_gpu_oracle as dc
from .dc_ta_packs import BLEND, USE_ALPHA, triangle, write_pack


def dual_vertex_strip(kind, x):
    # Area 1 starts with a pattern that would terminate the list if parsed as a PCW.
    intensity, uv16 = kind >= 13, kind % 2 == 0
    pcw = 0x8200004a | (intensity << 5) | uv16
    tsp = BLEND | USE_ALPHA | (2 << 22) | (3 << 6)
    data = struct.pack("<8I", pcw, 6 << 29, tsp, 2 << 27, tsp, 1 << 27, 0, 0)
    if intensity:
        data += struct.pack("<8f", 1., 0., 1., 0., 1., 1., 0., 0.)
    for i, (u, v) in enumerate(((x, 16), (x + 24, 16), (x, 40))):
        data += struct.pack("<I3f", 0xe0000000 | ((i == 2) << 28), u, v, 1.)
        data += struct.pack("<II", 0x3ea03ee0, 0) if uv16 else struct.pack("<2f", .3125, .4375)
        data += struct.pack("<2f", .5, 0.) if intensity else struct.pack("<2I", 0xff0000ff, 0)
        data += struct.pack("<8I", 0, 0, 0xffff0000, 0, 0, 0, 0, 0)
    return data


@unittest.skipUnless(sys.platform == "win32", "requires D3D11 WARP")
class TaVolumeTests(unittest.TestCase):
    def test_secondary_block_and_following_strip(self):
        sys.path.insert(0, str(dc.ROOT / "port/tools"))
        self.addCleanup(sys.path.pop, 0)
        from dpimg import Image
        data = b"".join(dual_vertex_strip(kind, 16 + 32 * (kind - 11)) for kind in range(11, 15))
        data += triangle(2, 144, 16, base=0xffff0000, tsp=BLEND | USE_ALPHA | (1 << 21))
        data += triangle(2, 176, 16, base=0xffffffff, tex=2 << 27, offset=0xff000000,
                         fog=1 << 22, tsp=BLEND | USE_ALPHA | (3 << 6))
        vram = bytearray(dc.VRAM_SIZE)
        struct.pack_into("<H", vram, 26, 0xffff)
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            folder = root / "pack"
            write_pack(folder, [(1, (b"", b"", data, b"", b""))], vram)
            path = folder / "stream.bin"
            raw = path.read_bytes()
            fields = list(dc.HEADER.unpack_from(raw))
            fields[1] = 2
            fields[154:154] = [0xff113355, 0, 0xff808080]
            path.write_bytes(dc.HEADER_V2.pack(*fields) + raw[dc.HEADER.size:])
            expected = dc.render(dc.load_pack(folder))
            exe = dc.build(root / "bin/pvr_gpu_replay.exe")
            out = root / "out"
            subprocess.run([exe, "--pack", folder, "--out", out, "--warp"], check=True, timeout=30)
            actual = np.frombuffer(Image.open(out / "final.png").tobytes(), np.uint8).reshape(expected.shape)
            self.assertLessEqual(np.abs(actual.astype(np.int16) - expected).max(), 1)
            np.testing.assert_array_equal(actual[18, 18:180:32, :3], [
                [0, 0, 255], [0, 0, 255], [0, 128, 0], [0, 128, 0], [128, 0, 0], [17, 51, 85]])
