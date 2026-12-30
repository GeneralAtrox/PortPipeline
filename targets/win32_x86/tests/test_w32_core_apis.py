"""Core-only synthetic OS contract with a delay import, TLS and resources."""
import hashlib
from pathlib import Path
import shutil
import struct
import subprocess

import pytest
from test_w32_port import HERE, Writer, build, compilers, image
from w32_discover import directories


def os_image(root, attr):
    ws = image(root, [("kernel32.dll", "GetCurrentThreadId")])
    data, base = ws.buf, ws.base
    struct.pack_into("<I", data, 152+92, 16)
    struct.pack_into("<II", data, 152+112, 0x5140, 192)
    for i, key in enumerate((6, 1, 0x409)):
        link = (i+1)*24 | (0x80000000 if i < 2 else 0)
        struct.pack_into("<HII", data, 0x5140+24*i+14, 1, key, link)
    struct.pack_into("<II", data, 0x5140+72, 0x51a0, 36)
    struct.pack_into("<H4s", data, 0x51a0, 2, "OK".encode("utf-16le"))
    struct.pack_into("<II", data, 152+168, 0x5040, 24)
    struct.pack_into("<6I", data, 0x5040, base+0x5070, base+0x5078, base+0x5080, base+0x5090, 8, 0)
    struct.pack_into("<II", data, 0x5070, 42, 23)
    struct.pack_into("<I", data, 0x5090, base+0x1010)
    struct.pack_into("<II", data, 152+200, 0x50a0, 64)
    off = 0 if attr else base
    struct.pack_into("<5I", data, 0x50a0, attr, off+0x5100, off+0x50e0, off+0x5004, off+0x50f0)
    struct.pack_into("<I", data, 0x50f0, off+0x5120)
    data[0x5100:0x510d] = b"kernel32.dll\0"
    data[0x5122:0x5135] = b"GetCurrentThreadId\0"
    x = dict(base=base, dirs={9: (0x5040, 24), 13: (0x50a0, 64)},
             sections=[dict(va=base+0x5000, vsize=512, flags=0xc0000000),
                       dict(va=base+4096, vsize=512, flags=0x60000000)])
    row = directories(data, x)[base+0x5004]
    assert row["hmod"] == base+0x50e0
    ws.info["imports"][1].update(row, delay=True)
    for location in (0x50a0, 0x50b0, 0x5048, 0x5090):
        bad = data.copy()
        struct.pack_into("<I", bad, location, 0xfffffffe)
        with pytest.raises(ValueError):
            directories(bad, x)
    ws.info["exe_sha256"] = hashlib.sha256(data).hexdigest()
    (root/"image.bin").write_bytes(data)
    return ws


def test_core_apis(tmp_path, compilers):
    ws = os_image(tmp_path, 1)
    writer = Writer(tmp_path/"src")
    writer.tables(ws, [0x101000, 0x101010, 0x101020, 0x101030, 0x101040], Path("sample.exe"))
    media = tmp_path/"media"
    media.mkdir()
    shutil.copy2(tmp_path/"image.bin", media/"sample.exe")
    src = [tmp_path/"src"/name for name in writer.hashes] + [HERE/"w32_core_apis.c"]
    for out, binary in compilers(tmp_path, [], build.runtime([])+src, matrix=False):
        result = subprocess.run([binary, "--headless", "--addons", "off", "--image", tmp_path/"image.bin",
                                 "--media", media, "--save", out/"save"], cwd=out, capture_output=True, timeout=30)
        assert result.returncode == 4 and b"W32 exit=0 frames=0" in result.stderr, result.stderr
        assert b"core APIs passed" in result.stderr and b"hook_count=0" in result.stderr


def test_registration_is_the_only_pack_dependent_core_input(tmp_path, monkeypatch):
    seen = []

    def record(sources, obj, cc, env, flags, clang, **kwargs):
        reg = next(path for path in sources if path.name == "w32_pack_reg.c")
        seen.append((flags, reg.read_text(), (reg.parent/"w32_active.inc").read_text()))
        return []

    monkeypatch.setattr(build, "compile_all", record)
    for packs in ([], ["audio"], ["d3d7", "gdi"], ["d3dx9"]):
        build.compile_units(tmp_path, build.runtime(packs), {"VCTOOLSINSTALLDIR": "."}, tmp_path, packs=packs)
    assert all(flags == seen[0][0] for flags, _, _ in seen)
    assert len({reg for _, reg, _ in seen}) == len({inc for _, _, inc in seen}) == 4
    assert not any("W32_HAS_" in flag for flag in seen[0][0])
