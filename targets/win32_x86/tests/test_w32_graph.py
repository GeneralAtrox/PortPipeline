"""Translated stdcall IAT and vtable calls across an in-flight movie rewind."""
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import uuid

from test_w32_port import HERE, Writer, build, compilers, image
from w32_discover import Workspace
from x86core import func


def fixture(root, monkeypatch):
    module = image(root, [("ole32.dll", n) for n in
                          ("CoInitializeEx", "CoCreateInstance", "CoUninitialize")])
    data = module.buf
    ids = ["e436ebb3-524f-11ce-9f53-0020af0ba770", "36b73880-c2c8-11cf-8b46-00805f6cef60"]
    ids.extend("56a868"+i+"-0ad4-11ce-b03a-0020af0ba770"
               for i in ("a9", "b1", "c0", "b4", "b3", "b2", "b5", "b6"))
    for i, value in enumerate(ids):
        data[0x2200+16*i:0x2210+16*i] = uuid.UUID(value).bytes_le
    name = "intro.wmv\0".encode("utf-16le")
    data[0x2300:0x2300+len(name)] = name
    graph, control, events, window, audio, seek, pos, basic, legacy = range(0x102000, 0x102024, 4)
    event, state = 0x102040, 0x102050
    results = []
    code = bytearray()

    def word(n):
        return struct.pack("<I", n)

    def call(obj, slot, *args):
        for arg in reversed(args):
            if isinstance(arg, tuple):
                code.extend(b"\xff\x35"+word(arg[0]))  # push [guest cell]
            else:
                code.extend(b"\x68"+word(arg))
        if obj:
            code.extend(b"\x8b\x0d"+word(obj)+b"\x51\x8b\x01\xff\x90"+word(4*slot))
        else:
            code.extend(b"\xff\x15"+word(0x105000+4*slot))
        code.extend(b"\xa3"+word(0x102400+4*len(results)))
        results.append(slot)

    call(None, 1, 0, 2)
    call(None, 2, 0x102200, 0, 1, 0x102220, graph)
    call(graph, 3, (graph,), 0)
    call(graph, 13, 0x102300, 0)
    for i, obj in zip((3, 4, 5, 6, 1, 7, 8, 9), (control, events, window, audio, seek, pos, basic, legacy)):
        call(graph, 0, 0x102200+16*i, obj)
    call(events, 13, (0x102080,), 0x8412, 0xabcdef)
    call(legacy, 7, 0x102084)
    call(window, 29, (0x102080,))
    call(window, 30, 0x102088)
    call(audio, 7, 0xfffffc18)
    call(audio, 8, 0x10208c)
    call(seek, 10, 0x102090)
    call(pos, 7, 0x102098)
    call(basic, 34, 0x1020a0, 0x1020a4)
    call(control, 7)
    call(control, 10, 0, state)
    call(control, 8)
    call(control, 10, 0, state+4)
    call(control, 7)
    start = bytes(code)+b"\xc3"
    code.clear()
    call(legacy, 9, 0xffffffff, event+12)
    call(events, 8, event, event+4, event+8, 0)
    call(events, 12, (event,), (event+4,), (event+8,))
    call(control, 10, 0, state+8)
    call(seek, 12, 0x1020a8)
    call(control, 9)
    for obj in (legacy, basic, pos, seek, audio, window, events, control, graph):
        call(obj, 2)
    call(None, 3)
    end = bytes(code)+b"\xc3"
    assert len(start) < 0x400 and len(end) < 0x400
    assert len(results) == 42
    struct.pack_into("<I", data, 376+8, 0x1000)
    data[0x1100:0x1100+len(start)] = start
    data[0x1500:0x1500+len(end)] = end
    ws = Workspace.__new__(Workspace)
    ws.base, ws.buf = module.base, data
    ws.imports = {r["slot"]: (r["dll"]+"."+r["name"], "code", None) for r in module.info["imports"]}
    ws.sections = [dict(va=0x101000, vsize=4096, rawsize=4096)]
    ws.starts = [0x101100, 0x101500]
    ws.functions = {a: dict(addr=a) for a in ws.starts}
    monkeypatch.setattr(func, "PORT", True)
    writer = Writer(root/"src")
    results = {addr: func.translate(ws, addr) for addr in ws.starts}
    writer.analyse(results.items(), data)
    for addr, r in results.items():
        assert r.c and "xb_import(" in r.c, r.blockers
        writer.add(addr, r.c, {a: data[a-ws.base:a-ws.base+i.size] for a, i in r.walk.insns.items()})
    writer.flush_fast()
    assert [n for n in writer.hashes if n.startswith("fast_")] == ["fast_00000.c"]
    module.info["exe_sha256"] = hashlib.sha256(data).hexdigest()
    (root/"image.bin").write_bytes(data)
    media = root/"media"
    media.mkdir()
    (media/"sample.exe").write_bytes(data)
    (media/"intro.wmv").write_bytes(b"no codec")
    writer.tables(module, [0x101000, *ws.starts], Path("sample.exe"))
    return [root/"src"/name for name in writer.hashes]+[HERE/"w32_graph_test.c"]


def test_translated_graph(tmp_path, compilers, monkeypatch):
    sources = build.runtime(["audio"])+fixture(tmp_path, monkeypatch)
    reference = None
    for out, binary in compilers(tmp_path, ["audio"], sources):
        for rewind in (False, True):
            cmd = [binary, "--headless", "--fixed-clock", "1", "--addons", "off", "--trace-route" if rewind else "--trace",
                   "--image", tmp_path/"image.bin", "--media", tmp_path/"media", "--save", out/str(rewind)]
            if rewind:
                cmd += ["--history-test", "3,2"]
            run = subprocess.run(cmd, capture_output=True, text=True, cwd=tmp_path, timeout=30)
            log = run.stderr
            assert run.returncode == 0 and "W32 exit=0 frames=4" in log and "hook_count=0" in log, log
            assert ("call 00101100 " in log) == (not rewind) and "import ole32.dll!CoCreateInstance" in log
            frames = re.findall(r"^frame=\d+ .*", log, re.M)
            assert len(frames) == 4+rewind, log
            if rewind:
                assert "preview cancelled frame=3" in log and "rewind committed frame=2" in log, log
                assert frames[2] == frames[3]
            reference = reference or frames
            assert frames[:2]+frames[-2:] == reference
            print(out.name, rewind, frames)
