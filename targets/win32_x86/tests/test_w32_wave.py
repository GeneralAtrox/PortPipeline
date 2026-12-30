"""Wave A regression tests. Only synthetic images are linked or executed."""
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess

from test_w32_port import HERE, Writer, build, compilers, image
from w32_discover import Workspace
from x86core import func


def fixture(root, monkeypatch):
    module = image(root)
    data = module.buf
    struct.pack_into("<I", data, 376+8, 0x1000)
    loop = bytes.fromhex("31c0 b902000000") + b"\x40"*610 + bytes.fromhex("49 0f85") + struct.pack("<i", -617) + b"\xc3"
    programs = {
        0x101100: loop,
        0x101500: bytes.fromhex("b82a000000 833d0020100000 74f7 c3"),
        0x101600: bytes.fromhex("f390 ebfc"),
        0x101700: bytes.fromhex("ff0500201000 75f8 c3"),
        0x101900: bytes.fromhex("b82a000000 c3"),
        0x101800: bytes.fromhex("8b00 85c0 75fa c3"),
    }
    for addr, code in programs.items():
        data[addr-module.base:addr-module.base+len(code)] = code
    ws = Workspace.__new__(Workspace)
    ws.base, ws.buf, ws.imports = module.base, data, {}
    ws.sections = [dict(va=0x101000, vsize=4096, rawsize=4096)]
    ws.starts = list(programs)
    ws.functions = {a: dict(addr=a) for a in ws.starts}
    monkeypatch.setattr(func, "PORT", True)
    results = {a: func.translate(ws, a) for a in ws.starts}
    for r in results.values():
        assert r.c, r.blockers
    monkeypatch.syspath_prepend(str(HERE.parents[1]/"x86_core"))
    from xbref import machine, ops_int  # register integer handlers
    cpu = machine.Machine(bytes(data), ws.base, bytes(machine.SCR_SIZE+machine.STK_SIZE))
    cpu.run(machine.Fn(ws.starts[0], results[ws.starts[0]].walk.insns, {}, {}),
            machine.Vec([0]*7, 0, [0]*16, [0]*8))
    assert cpu.r[:2] == [1220, 0]
    writer = Writer(root/"src")
    writer.analyse(results, data)
    for addr, r in results.items():
        writer.add(addr, r.c, {a: data[a-ws.base:a-ws.base+i.size] for a, i in r.walk.insns.items()})
    module.info["exe_sha256"] = hashlib.sha256(data).hexdigest()
    (root/"image.bin").write_bytes(data)
    (root/"media").mkdir()
    (root/"media/sample.exe").write_bytes(data)
    writer.tables(module, [0x101000, 0x101040, *ws.starts], Path("sample.exe"))
    sources = [root/"src"/name for name in writer.hashes]
    shards = [p.read_text() for p in sources if p.name.startswith("fast_")]
    assert max(len(s.splitlines()) for s in shards) <= 395
    fast = "\n".join(shards)
    assert fast.count("w_yield();") == 2
    assert "W_TAIL xb_fn_00101100_fast0" in fast and "W_TAIL xb_fn_00101100_fast2" in fast
    assert re.search(r"if \(W_TICK\(\)\) \{ .*c->ecx = ecx; .*w_tick\(c,esp\); .*ecx = c->ecx;", fast)
    return sources + [HERE/"w32_wave.c"]


def test_wave(tmp_path, compilers, monkeypatch):
    packs = ["d3d_common", "d3d9"]
    sources = build.runtime(packs)+fixture(tmp_path, monkeypatch)
    # FNV-1a of 480 XRGB rows, 321 pixels of 0x3377aa then 319 black.
    reference = "9f18fdc5"
    for out, binary in compilers(tmp_path, packs, sources, graphics=True):
        cache = out/"dxbc"
        for i, args in enumerate(([], ["--wall-clock"], ["--wall-clock", "--trace-route"],
                                  ["--wall-clock", "--history-test", "2,1"])):
            cmd = [binary, "--headless", "--warp", "--addons", "off", "--size", "640x480",
                   "--image", tmp_path/"image.bin", "--media", tmp_path/"media", "--save", out/str(i), *args]
            run = subprocess.run(cmd, cwd=tmp_path, env=dict(os.environ, W32_DXBC_CACHE=str(cache)),
                                 capture_output=True, text=True, timeout=90)
            assert run.returncode == 0 and "hook_count=0" in run.stderr, run.stderr
            key = re.search(r"wave hash=(\w+)", run.stderr)[1]
            assert key == reference
            assert re.findall(r"^frame=\d+ .*xrgb=(\w+)", run.stderr, re.M) == ([] if i in (1, 3) else [key]*2)
            if i == 3:
                assert "historical GPU pick frame=1" in run.stderr and "rewind committed frame=1" in run.stderr
            stamps = {p.name: p.stat().st_mtime_ns for p in cache.glob("*.dxbc")}
            if not i:
                assert len(stamps) >= 160
                cold = stamps
            else:
                # Live blits and the F6 pick pass each add a specialization.
                assert cold.items() <= stamps.items()
                cold = stamps


def test_bundle_keys(tmp_path):
    root = tmp_path/"src"
    root.mkdir()
    paths = []
    for i in range(17):
        p = root/f"fast_{i:05}.c"
        body = '#include "dep.h"\n' if not i else ""
        p.write_text(body + f"int test{i}(void) {{ return {i}; }}\n")
        paths.append(p)
    (root/"dep.h").write_text('#include "nested.h"\n')
    nested = root/"nested.h"
    nested.write_text("#define A 1\n")
    env = build.environment("14.44")

    def compile_set():
        objects = build.compile_units(tmp_path, paths, env, tmp_path, True)
        assert [o.stem for o in objects] == ["fast_bundle_00000", "fast_00016"]
        return [(o.stat().st_mtime_ns, o.with_suffix(".key").read_bytes()) for o in objects]

    initial = compile_set()
    (root/"unrelated.h").write_text("#error unused\n")
    assert initial == compile_set()
    nested.write_text("#define A 2\n")
    after = compile_set()
    assert initial[0] != after[0] and initial[1] == after[1]
