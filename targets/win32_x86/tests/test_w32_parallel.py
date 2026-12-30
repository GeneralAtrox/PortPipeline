"""Serial reference vs parallel and persisted Win32 output."""
import os
import sqlite3
import struct
import subprocess
import sys

from test_mapping import module, OPT
from test_w32_port import TOOLS
from w32_flow import Program, Step


def test_ordered_cache(tmp_path, monkeypatch):
    exe, dll = tmp_path/"main.exe", tmp_path/"side.dll"
    raw = module()
    struct.pack_into("<I", raw, OPT+28, 0x10000000)
    struct.pack_into("<I", raw, 513, 0x10001020)
    exe.write_bytes(raw)
    dll.write_bytes(raw)
    cache = tmp_path/"cache"

    def run(name, *options, base="0x11000000"):
        out = tmp_path/name
        result = subprocess.check_output([sys.executable, TOOLS/"gen_win32_x86.py", exe,
            "--dll", dll, "--dll-base", base, "--out", out, "--cache", cache, *options],
            text=True, env=dict(os.environ, W32_GEN_JOBS="2"))
        return result, {p.relative_to(out): p.read_bytes() for p in out.rglob("*") if p.is_file()}

    _, baseline = run("serial", "--jobs", "1", "--no-cache")
    assert run("parallel", "--no-cache")[1] == baseline and not cache.exists()
    cold, first = run("first")
    assert first == baseline and "hits 0, misses 2" in cold
    warm, second = run("warm")
    assert second == baseline and warm.count("Discovery hit") == 2 and "hits 2, misses 0" in warm
    db = next(cache.glob("*.sqlite"))
    with sqlite3.connect(db) as conn:
        conn.execute("UPDATE lifts SET body=X'00' WHERE addr=0x10001000")
    repaired, third = run("repair")
    assert third == baseline and "hits 1, misses 1" in repaired
    moved, actual = run("moved", base="0x12000000")
    assert moved.count("Discovery hit") == 1 and "hits 1, misses 1" in moved
    assert actual != baseline and actual == run("moved-ref", "--jobs", "1", "--no-cache", base="0x12000000")[1]
    monkeypatch.setenv("XBX86_SETJMP", "10003000")
    revised, actual = run("revised")
    assert "Discovery hit" not in revised and "hits 0, misses 2" in revised and actual == baseline
    monkeypatch.delenv("XBX86_SETJMP")
    raw[513] += 1
    dll.write_bytes(raw)
    changed, actual = run("changed")
    assert changed.count("Discovery hit") == 1 and "hits 1, misses 1" in changed
    assert actual != baseline and actual == run("changed-ref", "--jobs", "1", "--no-cache")[1]


def test_seeds_live_inputs_and_indirect_continuations(monkeypatch):
    p = Program()
    steps = []
    for i, (use, define, call) in enumerate([(1, 0, False), (0, 0, True), (4, 64, False), (64, 0, False)]):
        s = Step()
        s.labels, s.gotos = [], []
        s.use, s.define, s.indirect, s.flow = use, define, call, call
        s.target, s.ends, s.mn = None, i == 3, "call" if call else "mov"
        steps.append(s)
    p.functions[1] = steps
    p.uses[1] = p.exits[1] = 0
    monkeypatch.setattr(p, "registers", lambda _: None)
    monkeypatch.setattr("w32_fsw.solve", lambda *_: {})
    initial = []
    original = p.local

    def observe(*args):
        initial.append((p.any_use, p.any_exit))
        return original(*args)

    monkeypatch.setattr(p, "local", observe)
    p.solve()
    assert initial[0] == (1, 4)
    assert (p.any_use, p.any_exit) == (5, 4)


def test_function_metadata_invalidation():
    from types import SimpleNamespace
    from w32_parallel import keys

    ws = SimpleNamespace(base=4096, sections=[], imports={}, sealed_ends={}, starts=[4096, 8192],
                         boundaries=set(), functions={4096: {}, 8192: {}})
    original = dict(keys(ws))
    ws.functions[4096]["names"] = ["owner"]
    named = dict(keys(ws))
    assert original[4096] != named[4096] and original[8192] == named[8192]
    ws.functions[4096]["loop_owner"] = 8192
    assert dict(keys(ws))[8192] != named[8192]
