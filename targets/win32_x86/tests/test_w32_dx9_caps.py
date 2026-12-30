"""Translated PE32 adapter qualification and a programmable D24S8 WARP draw.

Uses synthetic SM1 tokens. The private media scan remains separate from CI.
"""
import hashlib
from pathlib import Path
import re
import struct
import subprocess

from test_w32_port import HERE, Writer, build, compilers, image
from w32_discover import Workspace
from x86core import func


def fixture(root, monkeypatch):
    module = image(root, [("d3d9.dll", "Direct3DCreate9")])
    data = module.buf
    api, dev, vs, ps = 0x102000, 0x102004, 0x102008, 0x10200c
    ident, caps, pp = 0x102100, 0x102600, 0x102800
    result = 0x102900
    code = bytearray()
    functions = {}

    def word(n):
        return struct.pack("<I", n)

    def call(obj, slot, *args):
        nonlocal result
        for arg in reversed(args):
            if isinstance(arg, tuple):
                code.extend(b"\xff\x35"+word(arg[0]))
            else:
                code.extend(b"\x68"+word(arg))
        code.extend(b"\x8b\x0d"+word(obj)+b"\x51\x8b\x01\xff\x90"+word(4*slot))
        code.extend(b"\xa3"+word(result))
        result += 4

    def finish(rva, end):
        code.append(0xc3)
        assert rva+len(code) <= end
        data[rva:rva+len(code)] = code
        functions[module.base+rva] = dict(addr=module.base+rva)
        code.clear()

    def words(rva, *values):
        struct.pack_into(f"<{len(values)}I", data, rva, *values)

    # SDK 31, HAL, HWVP, X8R8G8B8, one backbuffer and auto D24S8.
    words(0x2800, 640, 480, 22, 1, 0, 0, 1, 0, 1, 1, 75, 0, 0, 0)
    code.extend(b"\x6a\x1f\xff\x15"+word(0x105004)+b"\xa3"+word(api))
    call(api, 5, 0, 0, ident)
    call(api, 14, 0, 1, caps)
    call(api, 9, 0, 1, 22, 22, 1)
    call(api, 12, 0, 1, 22, 22, 75)
    call(api, 10, 0, 1, 22, 2, 1, 75)
    call(api, 10, 0, 1, 22, 1, 1, 21)
    for fmt in (21, 22, 23, 25, 26, 60, 61, 62, 0x31545844, 0x32545844, 0x33545844, 0x34545844, 0x35545844):
        call(api, 10, 0, 1, 22, 0, 3, fmt)
    call(api, 10, 0, 1, 22, 0, 4, 51)
    call(api, 10, 0, 1, 22, 0, 5, 0x31545844)
    call(api, 16, 0, 1, 0, 64, pp, dev)
    finish(0x1100, 0x1600)
    # VS passes position and UV. PS reads negative U, positive V and luminance.
    words(0x2a00, 0xfffe0101, 1, 0xc00f0000, 0x90e40000, 1, 0xe00f0000, 0x90e40001, 65535)
    words(0x2a40, 0xffff0101, 66, 0xb00f0000, 4, 0x800f0000, 0xb0e40000, 0xa0e40000, 0xa0e40001, 65535)
    words(0x2a80, 0, 2, 12 << 16, 0x50001, 255, 17)
    struct.pack_into("<15f", data, 0x2b00, -.8, -.8, .5, 0, 0, 0, .8, .5, 0, 0, .8, -.8, .5, 0, 0)
    words(0x2b80, *([0x3f000000]*2+[0x3f800000]*2+[0x3f000000]*2+[0]*2))
    call(dev, 91, 0x102a00, vs)
    call(dev, 106, 0x102a40, ps)
    call(dev, 86, 0x102a80, 0x102010)
    call(dev, 87, (0x102010,))
    call(dev, 92, (vs,))
    call(dev, 107, (ps,))
    call(dev, 109, 0, 0x102b80, 2)
    call(dev, 57, 22, 1)
    call(dev, 57, 52, 1)
    call(dev, 57, 56, 3)
    call(dev, 57, 57, 7)
    finish(0x1600, 0x1a00)
    call(dev, 41)
    call(dev, 43, 0, 0, 7, (0x102014,), 0x3f800000, 7)
    call(dev, 83, 4, 1, 0x102b00, 20)
    call(dev, 42)
    call(dev, 17, 0, 0, 0, 0)
    finish(0x1a00, 0x2000)
    words(0x2020, (result-0x102900)//4)
    words(376+8, 4096)
    ws = Workspace.__new__(Workspace)
    ws.base, ws.buf = module.base, data
    ws.imports = {r["slot"]: (r["dll"]+"."+r["name"], "code", None) for r in module.info["imports"]}
    ws.sections = [dict(va=0x101000, vsize=4096, rawsize=4096)]
    ws.starts, ws.functions = list(functions), functions
    monkeypatch.setattr(func, "PORT", True)
    writer = Writer(root/"src")
    for addr in ws.starts:
        probe = func.translate(ws, addr)
        assert probe.c and "xb_calli(" in probe.c, probe.blockers
        if addr == 0x101100:
            assert "xb_import(" in probe.c
        writer.add(addr, probe.c, {a: data[a-ws.base:a-ws.base+i.size] for a, i in probe.walk.insns.items()})
    module.info["exe_sha256"] = hashlib.sha256(data).hexdigest()
    (root/"image.bin").write_bytes(data)
    (root/"media").mkdir()
    (root/"media/sample.exe").write_bytes(data)
    writer.tables(module, [0x101000, *ws.starts], Path("sample.exe"))
    return [root/"src"/name for name in writer.hashes]+[HERE/"w32_dx9_caps.c"]


def test_halo_caps(tmp_path, compilers, monkeypatch):
    packs = ["d3d_common", "d3d9"]
    sources = build.runtime(packs)+fixture(tmp_path, monkeypatch)
    reference = ["1ed249c5", "c85d45c5", "fa01f7c5", "9fc59fc5", "b9eb65c5",
                 "fa01f7c5", "506d9dc5", "506d9dc5"]
    for out, binary in compilers(tmp_path, packs, sources, graphics=True):
        for rewind in (False, True):
            cmd = [binary, "--headless", "--warp", "--fixed-clock", "1", "--addons", "off",
                   "--size", "640x480", "--image", tmp_path/"image.bin", "--media", tmp_path/"media",
                   "--save", out/str(rewind)]
            if rewind:
                cmd += ["--history-test", "3,2"]
            p = subprocess.run(cmd, capture_output=True, text=True, cwd=tmp_path, timeout=60)
            log = p.stderr
            assert p.returncode == 0 and "hook_count=0" in log and "scene picks=1,2 then 3" in log, log
            frames = re.findall(r"frame=\d+ .*xrgb=([0-9a-f]+) nonblank=1", log)
            print(out.name, rewind, frames)
            if rewind:
                assert "historical GPU pick frame=2" in log and "rewind committed frame=2" in log, log
                assert len(frames) == 9 and frames[2] == frames.pop(3)
            assert frames == reference, log
