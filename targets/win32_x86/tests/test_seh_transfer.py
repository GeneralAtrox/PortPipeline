"""Exercise generated handler3 code without loading a guest executable."""
import shutil
import struct
import subprocess
import sys
from pathlib import Path

import pytest

TARGET = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TARGET / "translator"), str(TARGET.parent / "x86_core/translator")]
from winx86 import seh
from winx86.workspace import Workspace
from x86core import func


def owner():
    ws = Workspace.__new__(Workspace)
    ws.base, ws.buf = 0x1000, bytearray(b"\xcc"*512)
    ws.sections = [dict(va=ws.base, vsize=512, rawsize=512)]
    # Establish FS:[0], save ESP and activate level 0. Invoke the local
    # cleanup from an ordinary path, then restore FS and return.
    code = bytes.fromhex("558bec 6aff 6800110000 68f0100000 64a100000000 50 64892500000000 "
                         "83ec10 8965e8 c745fc00000000")
    call = b"\xe8" + struct.pack("<i", 0xb0 - len(code) - 5)
    join = bytes.fromhex("8b4df0 64890d00000000 c9 c20400")
    ws.buf[:len(code+call+join)] = code+call+join
    # Filter returns the signed guest word at EXCEPTION_POINTERS. Handler
    # restores ESP, pops a real frame local and joins the ordinary epilogue.
    ws.buf[0x80:0x86] = bytes.fromhex("8b45ec 8b00 c3")
    landing = bytes.fromhex("8b65e8 5a 33c0 eb") + bytes([(len(code+call)-0x98) & 255])
    ws.buf[0x90:0x98] = landing
    ws.buf[0xb0:0xb4] = bytes.fromhex("ff45e4 c3")
    ws.buf[0xf0] = 0xc3
    struct.pack_into("<6I", ws.buf, 256, 0xffffffff, 0x1080, 0x1090, 0, 0, 0x10b0)
    roles = {0x1080: "filter", 0x1090: "handler", 0x10b0: "handler"}
    fn = dict(addr=ws.base, parts=list(roles.values()),
              exception_parts=[dict(addr=a, kind=kind) for a, kind in roles.items()])
    fn["seh3"] = seh.layout(ws.buf, ws.base, fn)
    ws.functions, ws.starts = {ws.base: fn, 0x10f0: {}}, [ws.base, 0x10f0]
    return ws


def test_judge_and_missing_metadata_remain_blocked(monkeypatch):
    ws = owner()
    monkeypatch.setattr(func, "PORT", False)
    assert "SEH filter or handler" in func.translate(ws, ws.base).blockers
    monkeypatch.setattr(func, "PORT", True)
    del ws.functions[ws.base]["exception_parts"]
    assert not func.translate(ws, ws.base).c


def test_seh_transfer(tmp_path, monkeypatch):
    ws = owner()
    monkeypatch.setattr(func, "PORT", True)
    r = func.translate(ws, ws.base)
    assert r.c and r.walk.rets == {4}, r.blockers
    assert set(r.walk.seh.roles) <= r.walk.insns.keys()
    assert not r.walk.calls
    cc = shutil.which("cl")
    if not cc:
        pytest.skip("needs a Visual Studio x64 shell")
    (tmp_path / "transfer.c").write_text(r.c + HARNESS)
    subprocess.run([cc, "/nologo", "/W4", "/WX", "/O2", "/fp:strict", f"/I{TARGET / 'runtime'}",
                    "transfer.c", "/Fetransfer.exe"], cwd=tmp_path, check=True)
    subprocess.run([tmp_path / "transfer.exe"], cwd=tmp_path, check=True)


HARNESS = r"""
#include <assert.h>
#include <stdlib.h>
static u32 mem[2048];
u32 rd32(u32 a) { assert(a < sizeof mem && !(a & 3u)); return mem[a/4]; }
void wr32(u32 a, u32 v) { assert(a < sizeof mem && !(a & 3u)); mem[a/4] = v; }
void xb_tick(XbCpu *c, u32 sp) { (void)c; (void)sp; }
void xb_segment_fault(XbCpu *c) { (void)c; abort(); }
void xb_trap(XbCpu *c, u32 a, u32 k) { (void)c; (void)a; (void)k; abort(); }
int main(void)
{
    XbCpu c = {0};
    const XbSehOwner *o = &xb_seh_owner_00001000;
    u32 node = 0x600u, bp = node+16u, i;
    c.fs_base = 0x80; c.esp = 0x800; c.ebp = 0x44; c.cf = 1;
    wr32(c.fs_base, 0xffffffffu);
    xb_fn_00001000(&c);
    assert(rd32(0x7fc-16-16-4) == 0x102fu);
    assert(c.esp == 0x808 && c.ebp == 0x44 && rd32(0x7fc-28) == 1 && rd32(c.fs_base) == 0xffffffffu);
    wr32(c.fs_base, node); wr32(node, 0xffffffffu); wr32(node+4, o->walker);
    wr32(node+8, o->table); wr32(node+12, 1);
    for (i=0; i<o->count; i++) {
        wr32(o->table+i*12, o->scopes[i].outer);
        wr32(o->table+i*12+4, o->scopes[i].filter);
        wr32(o->table+i*12+8, o->scopes[i].handler);
    }
    c.esp = 0x500; c.cf = 1;
    wr32(0x200, 0xffffffffu);
    assert(xb_seh_filter(&c, o, node, 0, 0x200) == XB_SEH_RESUME);
    assert(c.esp == 0x504 && c.cf && c.ebp == bp && rd32(node+12) == 1);
    wr32(0x200, 0);
    assert(xb_seh_filter(&c, o, node, 0, 0x200) == XB_SEH_SEARCH);
    wr32(0x200, 9);
    assert(xb_seh_filter(&c, o, node, 0, 0x200) == XB_SEH_ACCEPT);
    assert(xb_seh_transfer(&c, o, node, 0, 1) == XB_SEH_INVALID);
    assert(xb_seh_transfer(&c, o, node, 1, 0) == XB_SEH_CLEANED);
    assert(rd32(bp-28) == 1 && rd32(node+12) == 0);
    wr32(bp-24, 0x400); wr32(0x400, 0xc0ffee); wr32(bp, 0x88);
    assert(xb_seh_transfer(&c, o, node, 0, 1) == XB_SEH_LANDED);
    assert(c.eax == 0 && c.zf && c.edx == 0xc0ffee && c.ebp == 0x88 && c.esp == bp+12);
    assert(rd32(c.fs_base) == 0xffffffffu && rd32(node+12) == 0xffffffffu);
    assert(xb_seh_filter(&c, o, node, 0, 0x200) == XB_SEH_INVALID);
    return 0;
}
"""


def test_nested_cleanup_differential(tmp_path, monkeypatch):
    """Run nested local calls and two unwind steps against the same guest counters."""
    monkeypatch.setattr(func, "PORT", True)
    ws = owner()
    fn = ws.functions[ws.base]
    fn["exception_parts"].append(dict(addr=0x10c0, kind="handler"))
    fn["parts"].append("handler")
    struct.pack_into("<3I", ws.buf, 280, 1, 0, 0x10c0)
    ws.buf[0x2b:0x2f] = struct.pack("<i", 0xc0-0x2f)
    # Skip the nested CALL on unwind, as the dispatcher visits each scope.
    ws.buf[0xc0:0xcf] = bytes.fromhex("ff45e0 837dfc00 7505 e8e2ffffff c3")
    fn["seh3"] = seh.layout(ws.buf, ws.base, fn)
    result = func.translate(ws, ws.base)
    assert result.c and len(result.walk.seh.returns) == 3, result.blockers
    assert not result.walk.calls
    if not shutil.which("cl"):
        pytest.skip("needs MSVC")
    harness = HARNESS.replace("wr32(node+12, 1);", "wr32(node+12, 2);").replace(
        "assert(xb_seh_filter", """
    assert(xb_seh_transfer(&c, o, node, 2, 0) == XB_SEH_CLEANED);
    assert(c.esp == 0x504 && c.ebp == bp && rd32(node+12) == 1);
    assert(rd32(bp-32) == rd32(0x7fc-32) && rd32(bp-32) == 1 && rd32(bp-28) == 0);
    c.esp = 0x500; c.cf = 1;
    assert(xb_seh_filter""", 1)
    (tmp_path / "nested.c").write_text(result.c + harness)
    subprocess.run(["cl", "/nologo", "/W4", "/WX", "/O2", "/fp:strict", f"/I{TARGET / 'runtime'}",
                    "nested.c", "/Fenested.exe"], cwd=tmp_path, check=True)
    subprocess.run([tmp_path / "nested.exe"], cwd=tmp_path, check=True)


def test_eh4_encoded_table_and_live_cookie(tmp_path, monkeypatch):
    monkeypatch.setattr(func, "PORT", True)
    ws = owner()
    prolog = bytes.fromhex("558bec6afe680011000068f010000064a10000000050 83ec08 535657 "
                           "a180110000 3145f8 33c5 50 8d45f0 64a300000000 8965e8 c9c3")
    ws.buf[:len(prolog)] = prolog
    fn = ws.functions[ws.base]
    fn["parts"] = ["handler"]
    fn["exception_parts"] = [dict(addr=0x10b0, kind="handler")]
    struct.pack_into("<7I", ws.buf, 256, 0xfffffffe, 0, 0xffffffd8, 0, 0xfffffffe, 0, 0x10b0)
    fn["seh3"] = seh.layout(ws.buf, ws.base, fn)
    assert fn["seh3"]["cookie"] == 0x1180
    result = func.translate(ws, ws.base)
    assert result.c, result.blockers
    if not shutil.which("cl"):
        pytest.skip("needs MSVC")
    harness = HARNESS.split("int main")[0] + r"""
int main(void) {
    const XbSehOwner *o = &xb_seh_owner_00001000;
    XbCpu c = {0};
    u32 node = 0x600u, bp = node+16u, i, key = 0xabcd;
    c.fs_base = 0x80; c.esp = 0x500;
    wr32(c.fs_base, node); wr32(node+4, o->walker); wr32(node+8, o->table ^ key);
    wr32(o->cookie, key);
    for (i=0; i<4; i++) wr32(o->table+4*i, o->header[i]);
    wr32(o->table+16, 0xfffffffeu); wr32(o->table+24, 0x10b0);
    assert(xb_seh_transfer(&c, o, node, 0, 0) == XB_SEH_INVALID);
    wr32(bp-40, bp ^ key);
    assert(xb_seh_transfer(&c, o, node, 0, 0) == XB_SEH_CLEANED);
    assert(rd32(bp-28) == 1 && rd32(node+12) == 0xfffffffeu);
    wr32(node+8, o->table);
    assert(!xb_seh_scope(&c, o, node, 0));
    return 0;
}
"""
    (tmp_path / "cookie.c").write_text(result.c + harness)
    subprocess.run(["cl", "/nologo", "/W4", "/WX", "/O2", "/fp:strict", f"/I{TARGET / 'runtime'}",
                    "cookie.c", "/Fecookie.exe"], cwd=tmp_path, check=True)
    subprocess.run([tmp_path / "cookie.exe"], cwd=tmp_path, check=True)
