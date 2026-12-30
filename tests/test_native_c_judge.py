"""End-to-end faults use the kit runners, never mock the comparator or store probe."""
import json
import os
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools import native_c_judge as judge, stack_uninit_gate as gate


@pytest.fixture
def package(tmp_path):
    root = tmp_path / "port/native_c"
    root.mkdir(parents=True)
    (root / "leaf.c").write_text("void leaf(void) {}")
    path = root / "manifest.json"
    path.write_text('{"functions":{"10000":"leaf"}}')
    return path


@pytest.mark.parametrize("bad", [
    '{"functions":{"10000":"leaf","10000":"other"}}',
    '{"functions":{"10000":"leaf","0x10000":"other"}}',
    '{"functions":{"10000":"leaf"},"sources":["../*.c"]}',
    '{"functions":{"10000":"leaf"},"hooks":[]}',
    '{"functions":{"10000@OV":"leaf"}}',
    '{"functions":{"10000":"missing"}}',
    '{"functions":{"10000":{"symbol":"leaf"}}}',
    '{"functions":{"10001":"leaf"}}',
])
def test_bad_manifest(package, bad):
    package.write_text(bad)
    with pytest.raises(ValueError):
        judge.audit(package, "gc")


@pytest.mark.parametrize("fault", ["xbp_hook_add(1, 2)", "port_hook_call(1)", "dc_state_add(p)",
                                   "gc_trial(p)", "write_code(0x1234, 1)", "VirtualProtect(p)",
                                   "patch_u32(0x20, 0)", "gc_ho\\\nok_add(0, 1)"])
def test_header_scan(package, fault):
    (package.parent / "hidden.inc").write_text(f"void call(void) {{ {fault}; }}")
    with pytest.raises(ValueError, match="hook|forbidden"):
        judge.audit(package, "xbox")


def test_limits_macros_and_scope(package):
    package.write_text('{"functions":{"80010200":"native_80010200"}}')
    (package.parent / "leaf.c").write_text(
        "/* gc_hook_add(1) */\n#define FN(pc, x) void native_##pc(void) {x;}\nFN(80010200, (void)0)\n")
    judge.audit(package, "gc", True)
    (package.parent / "file.h").write_text("\n" * 401)
    with pytest.raises(ValueError, match="400"):
        judge.audit(package, "gc", True)
    assert judge.main(["gc", str(package), "--static"]) == 0


def test_physical_alias(package):
    package.write_text('{"functions":{"8c010000":"leaf","0c010000":"other"}}')
    with pytest.raises(ValueError, match="physical"):
        judge.audit(package, "dc")


@pytest.fixture
def suite(tmp_path, package):
    if os.name != "nt":
        pytest.skip("Windows MSVC store probe")
    state = tmp_path / "state"
    state.mkdir()
    (state / "code_ranges.txt").write_text("")
    (state / "xb_mem.bin").write_bytes(bytes(0x14000))
    (tmp_path / "image.bin").write_bytes(bytes(4096))
    (tmp_path / "image.json").write_text('{"base":65536, "image_size":4096}')

    def setup(console, body, expected="RET 7 0", clocks=None):
        pc = {"gc": "80010000", "dc": "8c010000", "xbox": "00010000"}[console]
        h = tmp_path / "harness" / pc
        h.mkdir(parents=True, exist_ok=True)
        package.write_text(json.dumps({"functions": {pc: "leaf"}}))
        meta = dict(name="fn_" + pc, addr=pc, signature=f"u32 fn_{pc}(u32 a)", ret="u32",
                    callees=[], params=[dict(kind="u32", storage="r4")])
        (h / "meta.json").write_text(json.dumps(meta))
        if console == "xbox":
            src = '#include "xb_rt.h"\nvoid leaf(XbCpu *c) {' + body + "}\n"
            vec = f"F {pc}\nV 0" + " 0" * 32 + "\n"
            exp = f"F {pc}\nV 0 OK 00000007 00000000 00000000 00000000 02f03004 " + "00000000 " * 4 + "\n"
            if clocks is not None:
                (h / "clocks.json").write_text(json.dumps({"0": clocks}))
        else:
            vec = "V 0 dev\nR 7 0 0 0 0 0 0 0\nE\n"
            exp = "V 0 dev\n" + expected + "\nE\n"
            if console == "dc":
                src = '#include "tc_rt.h"\nu32 leaf(u32 a) {' + body + "}\n"
            else:
                src = '#include "gc_port.h"\nvoid leaf(const TcArgs *a, GcRet *o) {' + body + "}\n"
        (package.parent / "leaf.c").write_text(src)
        (h / "vectors.vec").write_text(vec)
        (h / "expected.txt").write_text(exp)
        return [console, str(package), "--workspace", str(tmp_path), "--pc", pc]
    return setup


def test_xbox_clock_control(suite):
    args = suite("xbox", "u32 esp = c->esp; XB_TICK(); (void)xb_rdtsc(); c->eax = 7; c->esp += 4;",
                 clocks=dict(ticks=1, rdtsc=1, calls=0))
    assert judge.main(args) == 0


@pytest.mark.parametrize("ticks,rdtsc,key", [(1, 0, "ticks"), (0, 1, "rdtsc")])
def test_xbox_missing_time(suite, capsys, ticks, rdtsc, key):
    args = suite("xbox", "c->eax = 7; c->esp += 4;", clocks=dict(ticks=ticks, rdtsc=rdtsc, calls=0))
    assert judge.main(args) == 1
    assert f"{key} delta" in capsys.readouterr().err


def test_xbox_reference_translation(suite, tmp_path, capsys):
    args = suite("xbox", "c->eax = 7; c->esp += 4;")
    assert judge.main(args) == 1
    assert "clocks.json" in capsys.readouterr().err
    ref = tmp_path / "ref.c"
    ref.write_text('#include "xb_rt.h"\nvoid xb_fn_00010000(XbCpu *c) {u32 esp = c->esp; XB_TICK(); '
                   'c->eax = 7; c->esp += 4;}')
    assert judge.main([*args, "--reference-c", str(ref)]) == 1
    assert "ticks delta" in capsys.readouterr().err


def test_xbox_register(suite, capsys):
    assert judge.main(suite("xbox", "c->eax = 9; c->esp += 4;", clocks=dict(ticks=0, rdtsc=0, calls=0))) == 1
    assert "eax" in capsys.readouterr().err


def test_dc_caller_visible(suite):
    assert judge.main(suite("dc", "wr32(0x8cff1000u, a); return a;")) == 0


@pytest.mark.parametrize("body,expected,reason", [
    ("return a + 1;", "RET 7 0", "return value r0"),
    ("wr32(0x8c030000u, a); return a;", "RET 7 0", "memory"),
    ("return a;", "RET 7 0\nCALL 8c012000", "tc_call delta"),
    ("wr32(0x8cff1000u, (u32)(uintptr_t)&a); wr32(0x8cff1000u, 0); return a;", "RET 7 0", "host pointer"),
])
def test_dc_faults(suite, capsys, body, expected, reason):
    assert judge.main(suite("dc", body, expected)) == 1
    assert reason in capsys.readouterr().err


GC = "o->kind = 1; o->r3 = a->r[0];"


def test_gc_big_endian(suite):
    args = suite("gc", GC + "wr32(0x80010004u, o->r3);", "RET 7 0 0\nW 80010004 00000007")
    assert judge.main(args) == 0


@pytest.mark.parametrize("body,reason", [
    ("wr64(0x817fd000u, (u64)(uintptr_t)&leaf);", "host pointer"),
    ("void *p = malloc(256); wr64(0x817fd000u, (u64)(uintptr_t)p); free(p);", "host pointer"),
    ("(void)tc_call(0x80010004u, a);", "tc_call delta"),
    ("++gc_calls;", "gc_calls delta"),
])
def test_gc_faults(suite, package, capsys, body, reason):
    args = suite("gc", GC + body)
    src = package.parent / "leaf.c"
    src.write_text('#include <stdlib.h>\n' + src.read_text())
    assert judge.main(args) == 1
    assert reason in capsys.readouterr().err


def test_gc_missing_call(suite, capsys):
    args = suite("gc", GC, "RET 7 0 0\nCALL 80010004")
    assert judge.main(args) == 1
    assert "tc_call delta" in capsys.readouterr().err


def test_xbox_invalid_reference_subset(suite, tmp_path):
    args = suite("xbox", "c->eax = 7; c->esp += 4;", clocks=dict(ticks=0, rdtsc=0, calls=0))
    h = tmp_path / "harness/00010000"
    vec = h / "vectors.vec"
    vec.write_text(vec.read_text() + "V 1" + " 0" * 32 + "\n")
    exp = h / "expected.txt"
    exp.write_text(exp.read_text() + "V 1 FAULT unmapped\n")
    assert judge.main(args) == 0


def test_dc_named_stack_global(suite, tmp_path, capsys):
    args = suite("dc", "wr32(0x8cff1000u, a); return a;")
    meta = tmp_path / "harness/8c010000/meta.json"
    meta.write_text(json.dumps(dict(json.loads(meta.read_text()), globals=["8cff1000"])))
    assert judge.main(args) == 1
    assert "memory 0x8cff1000" in capsys.readouterr().err


def test_xbox_stale_oracle(suite, tmp_path, capsys):
    args = suite("xbox", "c->eax = 7; c->esp += 4;")
    meta = tmp_path / "harness/00010000/meta.json"
    meta.write_text('{"xb_oracle":"old"}')
    assert judge.main(args) == 1
    assert "stale xbref" in capsys.readouterr().err


def test_gc_real_call(suite):
    body = GC + " (void)tc_call(0x80010004u, a);"
    assert judge.main(suite("gc", body, "RET 7 0 0\nCALL 80010004 7" + " 0" * 23)) == 0


def test_invalid_suites(tmp_path):
    f = tmp_path / "vectors.vec"
    for text in ("", "V 1 dev\nE\nV 1 hidden\nE\n"):
        f.write_text(text)
        with pytest.raises(ValueError):
            judge.ids(f)


def test_reader_scan(tmp_path):
    reader = tmp_path / "8c010000"
    reader.mkdir()
    (reader / "asm.txt").write_text(
        "  8c010000 add #-4,r15\n  8c010002 mov.l @r15,r0\n  8c010004 rts\n  8c010006 _nop\n")
    assert gate.reader_plan(tmp_path) == ({"8c010000": ["-4"]}, {})
    (tmp_path / "8c010008").mkdir()
    assert gate.main(["--packets", str(tmp_path)]) == 2


@pytest.mark.parametrize("fault,reason", [
    ("word", "SP-4"), ("count", "entry mismatch"), ("calls", "calls delta"),
    ("missing", "missing words"), ("empty", "missing or mismatched frame"), ("clock", "clock evidence")
])
def test_reader_parity(tmp_path, fault, reason):
    off, on = tmp_path / "off.jsonl", tmp_path / "on.jsonl"
    plan = {"8c010000": ["-4"]}
    record = {"frame": 3, "clock": {"calls": 9}, "readers": [
        {"pc": "8c010000", "words": {"-4": 4}}, {"pc": "8c010000", "words": {"-4": 7}}]}
    off.write_text(json.dumps(record))
    on.write_text(json.dumps(record))
    assert gate.parity(off, on, plan) == (1, 2)
    if fault == "word":
        record["readers"][1]["words"]["-4"] = 8
    if fault == "count":
        record["readers"].pop()
    if fault == "calls":
        record["clock"]["calls"] = 8
    if fault == "missing":
        record["readers"][0]["words"].clear()
    if fault == "clock":
        record["clock"].clear()
    on.write_text("" if fault == "empty" else json.dumps(record))
    with pytest.raises(ValueError, match=reason):
        gate.parity(off, on, plan)
