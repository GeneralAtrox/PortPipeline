"""Run a synthetic handler3 owner through the production loader and dispatcher.
Nearest existing: test_seh_transfer exercises the descriptor in isolation.
"""
import hashlib
from pathlib import Path
import struct
import subprocess

from test_w32_port import HERE, Writer, build, compilers, image
from w32_discover import Workspace
from winx86 import seh
from x86core import func


def fixture(root, monkeypatch):
    module = image(root)
    data = module.buf
    # Read one DWORD under level zero. The filter checks the exception code,
    # and the landing must recover the three saved registers from [EBP-18h].
    start, table, walker = 0x101100, 0x105080, 0x1011f0
    pro = bytes.fromhex("558bec 6aff 6880501000 68f0111000 64a100000000 50 64892500000000 "
                        "83ec10 535657 8965e8 c745fc00000000 8b4508 8b08 b801000000")
    body = pro + b"\xeb" + bytes([0x65-len(pro)-2])
    filt = bytes.fromhex("8b55ec 8b02 8b00 33c9 3d050000c0 0f94c1 8bc1 c3")
    landing = bytes.fromhex("8b65e8 33c0 c745fcffffffff 8b4df0 64890d00000000 5f5e5b c9 c20400")
    for offset, block in [(0, body), (0x40, filt), (0x60, landing), (0xf0, b"\xc3")]:
        data[0x1100+offset:0x1100+offset+len(block)] = block
    struct.pack_into("<3I", data, table-module.base, 0xffffffff, start+0x40, start+0x60)
    ws = Workspace.__new__(Workspace)
    ws.base, ws.buf, ws.imports = module.base, data, {}
    ws.sections = [dict(va=ws.base+4096, vsize=512, rawsize=512)]
    fn = dict(addr=start, parts=["filter", "handler"],
              exception_parts=[dict(addr=start+0x40, kind="filter"), dict(addr=start+0x60, kind="handler")])
    fn["seh3"] = seh.layout(data, ws.base, fn)
    ws.functions, ws.starts = {start: fn, walker: {}}, [start, walker]
    monkeypatch.setattr(func, "PORT", True)
    probe = func.translate(ws, start)
    assert probe.c, probe.blockers
    writer = Writer(root/"src")
    writer.add(start, probe.c, {a: data[a-ws.base:a-ws.base+i.size] for a, i in probe.walk.insns.items()})
    module.info["exe_sha256"] = hashlib.sha256(data).hexdigest()
    (root/"image.bin").write_bytes(data)
    (root/"media").mkdir()
    (root/"media/sample.exe").write_bytes(data)
    writer.tables(module, [0x101000, 0x101040, 0x101060, start], Path("sample.exe"))
    return [root/"src"/name for name in writer.hashes] + [HERE/"w32_live_seh.c"]


def test_live_seh(tmp_path, compilers, monkeypatch):
    sources = build.runtime([]) + fixture(tmp_path, monkeypatch)
    for out, binary in compilers(tmp_path, [], sources, force_matrix=True):
        cmd = [binary, "--headless", "--addons", "off", "--trace", "--image", tmp_path/"image.bin",
               "--media", tmp_path/"media", "--save", out/"save"]
        for mode, message in [("bad", "invalid SEH metadata"), ("none", "unhandled guest access violation"),
                              ("stack", "invalid SEH saved stack"),
                              ("unmapped", "read fault"), ("resume", "resumed"), ("nested", "unwound")]:
            p = subprocess.run([*cmd, "--fault", mode], capture_output=True, text=True, timeout=20)
            assert p.returncode == (4 if mode in ("resume", "nested") else 3), p.stderr
            assert message in p.stderr, p.stderr
            if mode == "nested":
                assert "SEH AV pc=00101130 address=71000000 owner=00101100 level=0 filter=1" in p.stderr
                assert "owner=00101060 level=0 filter=0" in p.stderr
                assert "owner=00101040 level=0 filter=1" in p.stderr
            if mode == "resume":
                assert "SEH AV pc=00101130 address=00000000 owner=00101100 level=0 filter=1" in p.stderr
                assert "owner=00101060 level=0 filter=-1" in p.stderr
