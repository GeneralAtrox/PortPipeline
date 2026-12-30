"""Proof and refusal tests for x86 leaf lowering.

Nearest existing: xbref's ordinary jobs script the callee. These jobs execute its
instructions and the generated C, including the CALL stack slot, on both paths.
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from types import SimpleNamespace

import pytest

TARGETS = Path(__file__).resolve().parents[1] / "targets"
XB = TARGETS / "xbox_x86"
sys.path[:0] = [str(XB / "translator"), str(XB / "port/tools")]
sys.path.append(str(TARGETS / "x86_core"))
from xbx86 import workspace
from x86core import func, leaf
from x86core.leaf import verify
from xbref import machine, vectors
import xbp_flags
import xbp_nativise
import xbp_opt
import xbp_shards as shards
import xbp_x87_block

BASE = 0x10000
KEY = f"{BASE:08x}"


def make(tmp_path, code, starts=(), flags=4):
    buf = bytes.fromhex(code)
    sec = dict(va=BASE, vsize=len(buf), rawsize=len(buf), flags=flags, name=".text")
    info = dict(base=BASE, image_size=len(buf), sections=[sec], thunk=dict(addr=0x40000, ordinals=[1]))
    catalog = dict(functions=[dict(addr=f"{BASE + n:08x}") for n in (0, *starts)])
    (tmp_path / "image.bin").write_bytes(buf)
    (tmp_path / "image.json").write_text(json.dumps(info))
    (tmp_path / "catalog_inputs.json").write_text(json.dumps(catalog))
    ws = workspace.Workspace(tmp_path)
    return ws, func.translate(ws, BASE)


def lowered(ws, r, tmp_path):
    raw = tmp_path / f"{KEY}.c"
    raw.write_text(xbp_x87_block.optimize(r.c))
    return xbp_opt.sources([raw], ws.info, tmp_path / "opt", {raw.name}, 0)[0].read_text()


@pytest.mark.parametrize("code,count,purge", [
    ("c3", 1, 0), ("90" * 19 + "c20400", 20, 4), ("eb0190c3", 2, 0),
    ("85c0740140c3", 4, 0), ("7401c3c3", 3, 0),
    ("558bec518be55dc3", 6, 0), ("83ec108d642410c3", 3, 0),
    ("f30f10c10f58c1c3", 3, 0), ("d9e8d9e0ddd8c3", 4, 0),
])
def test_known_stack_and_reachable_only(tmp_path, code, count, purge):
    ws, r = make(tmp_path, code)
    summary, reason = leaf.analyze(ws, r)
    assert reason is None and len(summary.edges) == count and summary.purge == purge
    text = shards.leaf(lowered(ws, r, tmp_path), r, summary, ws.info)
    assert "__forceinline" in text and "XB_TICK" not in text
    assert f"esp += {4 + purge}u;" in text


@pytest.mark.parametrize("code", [
    "90" * 20 + "c3", "90", "ebfe", "75fec3", "e2fec3", "e800000000c3", "ffd0c3",
    "ff1500000400c3", "ff2500000400", "ffe0", "ff248500000400", "eb7f", "7401c3c20400",
    "cc", "f4", "0f0b", "0f31c3", "0fa2c3", "fac3", "fbc3", "f7f1c3", "f090c3", "f3a4c3",
    "f3c3", "648b0000c3", "a100000400c3", "50c3", "5cc3", "89ccc3", "6689c4c3", "740150c3",
    "890424c3", "558bec8945045dc3", "66c3", "87e0c3", "60c3", "c9c3", "d9e8c3", "ddd8c3", "dbe3c3", "d9fec3", "d9e8" * 9 + "ddd8" * 9 + "c3",
    "7402d9e8c3", "0f53c1c3", "0f77c3", "d92bc3", "0faec0c3", "cd80c3",
])
def test_no_proof(tmp_path, code):
    ws, r = make(tmp_path, code)
    assert leaf.analyze(ws, r)[0] is None


@pytest.mark.parametrize("code,start", [("90c3", 1), ("eb00c3", 2), ("7400c3", 2), ("eb0190c3", 2)])
def test_body_boundaries(tmp_path, code, start):
    ws, r = make(tmp_path, code, (start,))
    assert not leaf.analyze(ws, r)[0]


def test_frame_helper_unknown_and_binding_barriers(tmp_path):
    ws, r = make(tmp_path, "90c3")
    assert not leaf.analyze(ws, r, {BASE})[0]
    assert not leaf.analyze(ws, r, {BASE + 1})[0]
    r.walk.inlined[BASE] = {BASE + 1}
    assert not leaf.analyze(ws, r)[0]
    r.walk.inlined.clear()
    r.flags.clear()
    assert not leaf.analyze(ws, r)[0]
    for flags in (0, 5):
        assert not leaf.analyze(*make(tmp_path, "c3", flags=flags))[0]


def test_manifest_off_hooks_and_roles(tmp_path):
    (tmp_path / "native_c").mkdir()
    (tmp_path / "native_c/manifest.json").write_text(json.dumps({"functions": {KEY: "native"}}))
    (tmp_path / "lib").mkdir()
    (tmp_path / "lib/xdk_functions.tsv").write_text("address\tname\n00010001\tSDK\n")
    native = SimpleNamespace(functions={}, sdk={2}, hook_sites={3, 4}, overrides={5}, instrumentation={6})
    kit = SimpleNamespace(native_c=native, game=tmp_path)
    bindings = dict(roles={"7": [0, 14, None], "8": [1, 3, None]}, native={"9": "override"})
    assert shards.reserved(kit, bindings) == {BASE, BASE + 1, *range(2, 10)}


@pytest.mark.parametrize("extra", [
    "#define xb_fn override\n", "xbp_menu_hide_now(0u, 1u);", "XB_TICK();", "xbp_hook_invoke(c, 0);",
    "trace(c);", "setjmp(*xb_sj_host(c));", "xbp_libc(0,c);", "xbp_role(0,c);", "xb_rdtsc();",
])
def test_reject_decorated_source(tmp_path, extra):
    ws, r = make(tmp_path, "8bc1c3")
    summary, _ = leaf.analyze(ws, r)
    text = lowered(ws, r, tmp_path)
    assert not shards.leaf(text.replace("eax = ecx;", extra + "eax = ecx;"), r, summary, ws.info)


def test_only_matching_direct_calls(tmp_path):
    ws, r = make(tmp_path, "e801000000c3c3", (6,))
    target = BASE + 6
    direct = xbp_nativise.rewrite(r.c, {target: 2})[0]
    def redirect(text, omit=()):
        return shards.caller(text, ws, {str(target): 2}, {"00010006"}, omit)
    out, used = redirect(direct)
    assert used and "XBP_LEAF_CALL" in out and "xb_fn_00010006, xb_leaf_00010006" in out
    assert "wr32(esp - 4u, 0x10005u)" in out and "XB_LOAD(c)" in out
    for bad in (direct.replace("2u,", "3u,"), direct.replace("10005u", "10004u"),
                direct.replace("10006u", "10007u"), direct.replace(" call ", " jmp "),
                direct.replace("XB_SAVE(c)", "XB_SAVE_GPRS(c)"), "XBP_CALLI(c, eax, 0u);"):
        assert redirect(bad) == (bad, set())
    assert not redirect(direct, {BASE})[1]
    ws.buf = b"\xff\xd0" + ws.buf[2:]
    assert not redirect(direct)[1]


def test_per_bit_liveness_and_faults(tmp_path):
    # cmp [eax], ecx / inc edx / ret. INC preserves only carry.
    ws, r = make(tmp_path, "390842c3")
    s, _ = leaf.analyze(ws, r)
    text = xbp_flags.leaf_flags(r.c, s)
    cmp = next(line for line in text.splitlines() if " cmp " in line)
    assert "rd32(eax)" in cmp and "cf =" in cmp and "pf =" not in cmp and "af =" not in cmp
    assert "XB_SAVE(c)" in text
    for code in ("39c8d3e0c3", "39c8740241c3c3", "39c8c3"):
        ws, r = make(tmp_path, code)
        s, _ = leaf.analyze(ws, r)
        assert xbp_flags.leaf_flags(r.c, s) == r.c
    ws, r = make(tmp_path, "390801c8c3")
    s, _ = leaf.analyze(ws, r)
    text = xbp_flags.leaf_flags(r.c, s)
    assert "rd32(eax)" in text and "(void)r;" in text
    assert xbp_flags.run({KEY: r.c})[KEY] == text
    for opaque in ("XB_SAVE(c); XBP_DIRECT_CALL(c, 0u, 0x10000u, xb_fn_00010000); XB_LOAD(c);",
                   "unknown();", "if (zf) cf = 1;", "xb_fpop(c);", "XB_TICK();"):
        assert not xbp_flags.run({KEY: r.c.replace("    /* 00010002", "    " + opaque + "\n    /* 00010002")})
    line = "    /* 00010000 cmp */ { cf = rd32(eax); df = 1; }"
    assert xbp_flags.prune(line, 0) == line
    for effect in ("a++", "*r", "opaque(a)"):
        text = line.replace("rd32(eax)", effect)
        assert xbp_flags.prune(text, 0) == text


def test_unmocked_reference_and_stack(tmp_path):
    ws, r = make(tmp_path, "8b44240440c20400")
    insns, _ = verify.composition(r, 4)
    m = machine.Machine(ws.buf, BASE, vectors.mem_image())
    v = vectors.base_vectors(BASE, xmm=True, fp=True)[0]
    m.run(machine.Fn(verify.CALLER, insns, {}, {}), v)
    assert m.r[0] == (v.stack[0] + 1) & 0xffffffff
    assert not m.calls and set(insns) == m.hit
    assert m.r[4] == machine.ENTRY_ESP + 4
    assert m.load(machine.ENTRY_ESP - 20, 4) == verify.CALLER + 21
    assert m.wset == set(range(machine.ENTRY_ESP - 20, machine.ENTRY_ESP))


@pytest.fixture(params=["cl", "clang-cl"])
def compiler(request):
    cc = shutil.which(request.param)
    if not cc or os.name != "nt":
        pytest.skip("needs a Visual Studio x64 shell")
    return cc


def test_composed_differential_and_mutants(tmp_path, compiler):
    # Real stack argument, dead flags, XMM, x87 push/pop, stack store, and a RET purge.
    ws, r = make(tmp_path, "8b44240439c801c80f57c1d9e8d95c2404c20400")
    summary, _ = leaf.analyze(ws, r)
    body = shards.leaf(lowered(ws, r, tmp_path), r, summary, ws.info)
    assert summary.xmm and summary.x87_peak == 1
    if not hasattr(machine.Machine, "from_workspace"):
        with pytest.raises(ValueError, match="read-only-aware"):
            verify.cases(ws, r, summary)
        return
    def run(code):
        return verify.check(ws, r, summary, lambda w: shards.harness(r, code, w),
                            shards.RUNTIME, compiler, os.environ, shards.EXTRA)
    assert run(body) >= 384
    with pytest.raises(ValueError, match="eax"):
        run(body.replace("XB_SAVE(c);", "eax ^= 1u; XB_SAVE(c);"))
    _, _, _, expected, _ = verify.cases(ws, r, summary)
    actual = [ln.rsplit(" ", 1)[0] if ln.startswith("Y ") else ln for ln in expected]
    verify.compare(expected, actual)
    for head in ("X ", "Y ", "W ", "V "):
        with pytest.raises(ValueError):
            verify.compare(expected, [ln for ln in actual if not ln.startswith(head)])


def test_slow_dispatch_boundaries(tmp_path, compiler):
    source = r'''
#include "xbp_direct_call.h"
#include <assert.h>
u32 xbp_call_slow_mask, xbp_hook_count, xbp_depth, xbp_ring[64], xbp_ring_at, xbp_ntouched;
u32 frames[512], *xbp_stack = frames;
u8 touched[2], *xbp_touched = touched;
u64 xbp_calls, xbp_ticks;
static int enter, leave, slow, fast;
int xbp_call_enter(XbCpu *c, u32 i, u32 pc) {
    assert(i == 1 && pc == 123 && c); ++enter;
    return xbp_hook_count ? XBP_ENTER_HANDLED : XBP_ENTER_TRACE;
}
void xbp_call_leave(const XbCpu *c, u32 pc, int tr) {
    assert(c && pc == 123 && tr); ++leave;
}
static void entry(XbCpu *c) { (void)c; ++slow; }
static void leaf(XbCpu *c) { (void)c; ++fast; }
static void invoke(void) {
    XbCpu c = {0};
    XBP_LEAF_CALL(&c, 1u, 123u, entry, leaf);
}
int main(void) {
    xbp_calls = xbp_ticks = 0x3fff; xbp_ring_at = 63; xbp_depth = 511;
    invoke();
    assert(xbp_calls == 0x4000 && xbp_ticks == 0x3fff && xbp_depth == 511);
    assert(frames[511] == 123 && xbp_ring[63] == 123 && xbp_ntouched == 1 && touched[1]);
    xbp_calls = xbp_ticks = 0x3ffff; xbp_depth = 512; frames[0] = 9;
    invoke();
    assert(xbp_calls == 0x40000 && xbp_ticks == 0x3ffff && xbp_depth == 512);
    assert(frames[0] == 9 && xbp_ring[0] == 123 && xbp_ntouched == 1);
    xbp_call_slow_mask = 1; invoke(); xbp_call_slow_mask = 0;
    xbp_hook_count = 1; invoke(); xbp_hook_count = 0;
    xbp_depth = 20000; invoke();
    assert(enter == 3 && leave == 3 && slow == 2 && fast == 2);
    xbp_depth = 0; invoke();
    assert(fast == 3 && xbp_calls == 0x40001 && xbp_ticks == 0x3ffff);
    return 0;
}
'''
    (tmp_path / "guards.c").write_text(source)
    subprocess.run([compiler, "/nologo", "/W4", "/WX", "/O2", "/fp:strict", f"/I{XB / 'runtime'}",
                    f"/I{shards.RUNTIME}", "guards.c"], cwd=tmp_path, check=True)
    subprocess.run([tmp_path / "guards.exe"], cwd=tmp_path, check=True)


def test_bundle_proof_and_invalidation(tmp_path, compiler, monkeypatch):
    ws, r = make(tmp_path, "e801000000c38bc1c3", (6,))
    pc, key = BASE + 6, f"{BASE + 6:08x}"
    callee = func.translate(ws, pc)
    bindings = {"slots": {str(pc): 1, str(BASE): 0}}
    (tmp_path / "direct_bindings.json").write_text(json.dumps(bindings))
    native = SimpleNamespace(functions={}, sdk=set(), hook_sites=set())
    kit = SimpleNamespace(variant=tmp_path, gen=tmp_path, wsdir=tmp_path, game=None,
                          native_c=native, guest="auto", passes={"direct_call"})
    paths = [tmp_path / f"{name}.c" for name in (KEY, key)]
    paths[0].write_text(xbp_nativise.rewrite(r.c, {pc: 1})[0])
    paths[1].write_text(callee.c)
    monkeypatch.setattr(shards, "_toolchain", lambda kit: (compiler, os.environ))
    def generate():
        units = shards.bundle(paths, {p.name for p in paths}, kit, {})
        return units[0].read_text()
    monkeypatch.delenv("XBP_VERIFY_LEAVES", raising=False)
    assert "XBP_LEAF_CALL" not in generate()
    monkeypatch.setenv("XBP_VERIFY_LEAVES", key)
    code = generate()
    if not hasattr(machine.Machine, "from_workspace"):
        assert "XBP_LEAF_CALL" not in code
        return
    assert "XBP_LEAF_CALL" in code and f"void xb_fn_{key}(XbCpu *c)\n{{" in code
    monkeypatch.delenv("XBP_VERIFY_LEAVES")
    assert generate() == code
    # Hot callers keep their own object for PGO. Returning to ordinary
    # placement must still use the cached proof for the callee.
    units = shards.bundle(paths, {p.name for p in paths}, kit, {}, hot={KEY})
    assert paths[0] in units and paths[1] not in units
    assert all("XBP_LEAF_CALL" not in unit.read_text() for unit in units)
    assert generate() == code
    monkeypatch.setenv("XBP_VERIFY_LEAVES", "off")
    assert "XBP_LEAF_CALL" not in generate()
    monkeypatch.delenv("XBP_VERIFY_LEAVES")
    assert generate() == code
    native.hook_sites.add(BASE + 3)
    assert "XBP_LEAF_CALL" not in generate()
    assert json.loads((tmp_path / "leaf_passes.json").read_text()) == {}


def test_unknown_reads_and_missing_edge(tmp_path):
    # Second branch can never be taken after the first JZ falls through.
    ws, r = make(tmp_path, "85c07403740140c3")
    summary, _ = leaf.analyze(ws, r)
    assert summary
    if hasattr(machine.Machine, "from_workspace"):
        with pytest.raises(ValueError, match="missing edge"):
            verify.cases(ws, r, summary)


@pytest.mark.parametrize("branch,flag", [
    ("72", "cf"), ("7a", "pf"), ("74", "zf"), ("78", "sf"), ("70", "of"),
])
def test_branch_union(tmp_path, branch, flag):
    ws, r = make(tmp_path, "39c8" + branch + "0201c801c8c3")
    summary, _ = leaf.analyze(ws, r)
    text = xbp_flags.leaf_flags(r.c, summary)
    cmp = next(line for line in text.splitlines() if " cmp " in line)
    assert [name for name in xbp_flags.FLAGS if f" {name} = " in cmp] == [flag]
