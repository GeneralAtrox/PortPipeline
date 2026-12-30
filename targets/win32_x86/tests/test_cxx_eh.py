"""Compiled synthetic MSVC x86 typed catches and nested destructor transitions."""
import shutil
import struct
import subprocess
import sys
from pathlib import Path

import pytest

TARGET = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TARGET / "translator"))
from winx86 import cxx
from winx86.workspace import Workspace
from x86core import func


def fixture(nested=True):
    w = Workspace.__new__(Workspace)
    w.base, w.buf, w.eh_imports = 0x1000, bytearray(1024), {}
    w.imports = {}
    w.sections = [dict(va=a, rawsize=512, vsize=512, code=a == w.base) for a in (0x1000, 0x1200)]

    def put(a, text):
        data = bytes.fromhex(text)
        w.buf[a-4096:a-4096+len(data)] = data

    def row(a, *values):
        struct.pack_into("<%dI" % len(values), w.buf, a-4096, *values)

    put(0x1000, "558bec6aff680011000064a1000000005064892500000000 51 8965f0 eb42")
    put(0x1060, "8b4df4 64890d00000000 c9 c3")
    put(0x1070, "8b45e0 ebeb")
    put(0x1080, "b870100000 c3")
    put(0x1090, "b860100000 c3")
    put(0x10a0, "b860100000 c3")
    put(0x1100, "b800120000 e906000000")
    put(0x1110, "c3")
    put(0x1120, "8365dc00 8345dc03 c3")
    put(0x1130, "6b45dc0a 83c002 8945dc c3")
    row(0x1200, 0x19930520, 6, 0x1240, 2 if nested else 1, 0x1280, 0, 0)
    row(0x1240, 0xffffffff, 0, 0, 0, 1, 0x1130, 2, 0x1120, 0, 0, 0xffffffff, 0)
    row(0x1280, 1, 3, 4, 2 if nested else 1, 0x12c0, 0, 4, 5, 1, 0x12e0)
    row(0x12c0, 8, 0x1300, 0xffffffe0, 0x1080, 0, 0, 0, 0x1090, 0, 0, 0, 0x10a0)
    put(0x1308, "2e3f415648404000")
    roots = [0x1080, 0x1090, 0x10a0] if nested else [0x1080]
    f = dict(addr=w.base, parts=["catch"]*len(roots), exception_parts=[dict(addr=a, kind="catch") for a in roots])
    w.functions = {w.base: f, 0x1100: {}, 0x1120: {}, 0x1130: {}}
    w.starts = sorted(w.functions)
    w.eh_tables = cxx.Reader(w.buf, w.base, w.sections)
    f["cxx"] = cxx.layout(w.eh_tables, f, {})
    return w


def test_single_and_corrupt_catch(monkeypatch):
    monkeypatch.setattr(func, "PORT", True)
    w = fixture(False)
    result = func.translate(w, w.base)
    assert result.c and result.walk.seh.joins == {(0x1080, 0x1070)}, result.blockers
    assert not {0x1080, 0x1070} & w.functions.keys()
    assert {0x1120, 0x1130} <= result.walk.inlined.keys()
    for offset, value in [(0x258, 3), (0x2cc, 0x1300), (0x28c, 2), (0x81, 0x1100), (0x81, 0x1001)]:
        w = fixture(False)
        struct.pack_into("<I", w.buf, offset, value)
        assert not func.translate(w, w.base).c
    w = fixture(False)
    w.buf[0x80] = 0xc3
    assert not func.translate(w, w.base).c
    monkeypatch.setattr(func, "PORT", False)
    assert not func.translate(fixture(), 0x1000).c


def test_rethrow_stops_only_at_proven_throw(monkeypatch):
    monkeypatch.setattr(func, "PORT", True)
    ws = fixture(False)
    ws.buf[0x80:0x8a] = bytes.fromhex("6a00 6a00 e8b7000000 c3")
    ws.buf[0x140:0x146] = bytes.fromhex("ff25 80130000")
    ws.functions[0x1140] = {}
    ws.starts.append(0x1140)
    ws.eh_imports[0x1380] = "_CxxThrowException"
    result = func.translate(ws, ws.base)
    assert result.c and result.walk.seh.terminal == {0x1084}
    assert 0x1089 not in result.walk.insns and not result.walk.seh.joins
    ws.eh_imports[0x1380] = "ordinary"
    assert not func.translate(ws, ws.base).c


def modern(flags=1):
    w = fixture()
    # EH cookie below the saved registers plus a separate /GS slot at EBP-20.
    code = bytes.fromhex("558bec6aff684011000064a10000000050 83ec18 a180130000 33c5 8945ec"
                         "53565750 8d45f4 64a300000000 8965f0")
    code += bytes((0xeb, 0x60-len(code)-2))
    w.buf[:len(code)] = code
    stub = bytes.fromhex("8b5424088d420c")
    for off in (0xd8, 0xf8):
        stub += bytes.fromhex("8b4a") + bytes([off]) + bytes.fromhex("33c8e8")
        stub += struct.pack("<i", 0x1180-0x1140-len(stub)-4)
    stub += bytes.fromhex("b800120000e9") + struct.pack("<i", 0x1110-0x1140-len(stub)-10)
    w.buf[0x140:0x140+len(stub)] = stub
    w.buf[0x180:0x18d] = bytes.fromhex("3b0d80130000 f27502f2c3 0f0b")
    w.functions.update({0x1110: {}, 0x1140: {}, 0x1180: {}})
    w.starts = sorted(w.functions)
    for off, value in [(0x200, 0x19930522), (0x220, flags), (0x2d0, 64), (0x380, 0x1234abcd)]:
        struct.pack_into("<I", w.buf, off, value)
    f = w.functions[w.base]
    f["cxx"] = cxx.layout(w.eh_tables, f, {})
    assert f["cxx"] and f["cxx"]["offsets"] == [0xffffffd8, 0xfffffff8]
    return w


@pytest.mark.parametrize("off", [0x149, 0x14a, 0x14d, 0x152, 0x182, 0x21c, 0x220, 0x2d4])
def test_bad_gs_check_or_extended_metadata(off):
    w = modern()
    w.buf[off] ^= 2
    assert not cxx.layout(w.eh_tables, w.functions[w.base], {})


def noexcept():
    return modern(flags=5)


@pytest.mark.parametrize("factory", [fixture, modern, noexcept])
def test_compiled_nested_catches(tmp_path, monkeypatch, factory):
    monkeypatch.setattr(func, "PORT", True)
    ws = factory()
    result = func.translate(ws, ws.base)
    assert result.c and len(result.walk.seh.joins) == 3, result.blockers
    if not shutil.which("cl"):
        pytest.skip("needs MSVC")
    image = ", ".join("0x%xu" % x for x in struct.unpack("<256I", ws.buf))
    (tmp_path / "eh.c").write_text(compiled_source(ws, result, image))
    subprocess.run(["cl", "/nologo", "/W4", "/WX", "/O2", "/fp:strict", f"/I{TARGET / 'runtime'}",
                    "eh.c", "/Feeh.exe"], cwd=tmp_path, check=True)
    subprocess.run([tmp_path / "eh.exe"], cwd=tmp_path, check=True)


def compiled_source(ws, result, image):
    source = result.c
    if result.walk.seh.record["cookie"]:
        for addr in (0x1110, 0x1140, 0x1180):
            r = func.translate(ws, addr)
            assert r.c, r.blockers
            source += r.c
        source += "#define CHECK_STUB 1\n"
    return source + HARNESS.replace("IMAGE_WORDS", image)


HARNESS = r"""
#include <stdlib.h>
#include <assert.h>
#include <string.h>
static const u32 img[] = {IMAGE_WORDS};
static u32 mem[2048];
u32 rd32(u32 a) { assert(a < sizeof mem && !(a & 3u)); return mem[a/4]; }
void wr32(u32 a, u32 v) { assert(a < sizeof mem && !(a & 3u)); mem[a/4] = v; }
#ifdef CHECK_STUB
static jmp_buf fail;
void xb_trap(XbCpu *c, u32 a, u32 k) {
    (void)c; assert(a == 0x118bu && k == 6); longjmp(fail, 1);
}
void xb_call(XbCpu *c, u32 addr) {
    if (addr == 0x1180u) xb_fn_00001180(c);
    else { assert(addr == 0x1110u); xb_fn_00001110(c); }
}
static void check_stub(u32 node, int corrupt) {
    XbCpu work = {0};
    work.esp = 0x300; wr32(work.esp+8, node);
    if (setjmp(fail)) { assert(corrupt); return; }
    xb_fn_00001140(&work);
    assert(!corrupt && work.eax == 0x1200u && work.esp == 0x304u);
}
#else
void xb_trap(XbCpu *c, u32 a, u32 k) { (void)c; (void)a; (void)k; abort(); }
#endif
void xb_segment_fault(XbCpu *c) { (void)c; abort(); }
void xb_tick(XbCpu *c, u32 sp) { (void)c; (void)sp; }
static int match(void *x, const XbCxxCatch *h) { return *(u32 *)x == h->type && h->flags == 8u; }
static int bind_obj(void *x, const XbCxxCatch *h, XbCpu *c, u32 bp) {
    (void)c; wr32(bp+h->offset, *(u32 *)x); return XB_CXX_MATCH;
}
int main(void) {
    XbCpu c = {0};
    const XbCxxOwner *o = &xb_cxx_owner_00001000;
    XbCxxSelection s;
    u32 node = 0x600, bp = node+12, type = 0x1300;
    memcpy(mem+1024, img, sizeof img);
    c.fs_base = 0x80; c.esp = 0x400;
    wr32(c.fs_base, 0xffffffffu);
    c.esp = bp+4; c.ebp = 0xf00d;
    xb_fn_00001000(&c);
    assert(c.esp == bp+8 && c.ebp == 0xf00d && rd32(c.fs_base) == 0xffffffffu);
    c.esp = 0x400;
    wr32(c.fs_base, node);
    assert(rd32(node) == 0xffffffffu && rd32(node+4) == o->stub);
    if (o->cookie) {
        u32 encoded = 0x1234abcdu ^ bp;
        assert(rd32(node-40) == encoded && rd32(node-8) == encoded);
        assert(xb_cxx_eh_valid(&c, o, node));
#ifdef CHECK_STUB
        check_stub(node, 0);
#endif
        wr32(node-40, 0);
#ifdef CHECK_STUB
        check_stub(node, 1);
#endif
        assert(xb_cxx_eh_unwind(&c, o, node, 0xffffffffu) == XB_CXX_INVALID);
        wr32(node-40, encoded); wr32(node-8, 0);
#ifdef CHECK_STUB
        check_stub(node, 1);
#endif
        assert(xb_cxx_eh_search(&c, o, node, &type, match, &s) == XB_CXX_INVALID);
        wr32(node-8, encoded); wr32(o->info+32, 0);
        assert(!xb_cxx_eh_valid(&c, o, node));
        wr32(o->info+32, o->eh_flags);
    }
    wr32(node+8, 3); wr32(node-4, 0x580); wr32(bp, 0xf00d);
    assert(xb_cxx_eh_search(&c, o, node, &type, NULL, &s) == XB_CXX_INVALID);
    type = 7;
    assert(xb_cxx_eh_search(&c, o, node, &type, match, &s) == XB_CXX_MATCH && s.handler == 1);
    wr32(node+8, 4);
    assert(xb_cxx_eh_search(&c, o, node, &type, match, &s) == XB_CXX_MATCH && s.handler == 2);
    wr32(node+8, 3);
    assert(xb_cxx_eh_transfer(&c, o, node, &type, match, bind_obj, &s) == XB_CXX_INVALID);
    type = 0x1300;
    assert(xb_cxx_eh_search(&c, o, node, &type, match, &s) == XB_CXX_MATCH && !s.handler);
    assert(xb_cxx_eh_transfer(&c, o, node, &type, match, bind_obj, &s) == XB_CXX_LANDED);
    assert(rd32(bp-36) == 32 && rd32(node+8) == 4 && c.eax == type);
    assert(c.esp == bp+8 && c.ebp == 0xf00d && rd32(c.fs_base) == 0xffffffffu);
    wr32(c.fs_base, node); c.esp = 0x400;
    assert(xb_cxx_eh_unwind(&c, o, node, 0xffffffffu) == XB_CXX_MATCH);
    assert(rd32(node+8) == 0xffffffffu);
    assert(xb_cxx_eh_search(&c, o, node, &type, match, &s) ==
           ((o->eh_flags & 4u) ? XB_CXX_TERMINATE : XB_CXX_SEARCH));
    wr32(o->unwind, 0);
    assert(xb_cxx_eh_unwind(&c, o, node, 0xffffffffu) == XB_CXX_INVALID);
    return 0;
}
"""


def test_folded_registration_requires_same_validated_map(monkeypatch):
    from w32_discover import catalog_inputs
    monkeypatch.setattr(func, "PORT", True)
    w = fixture(False)
    # Two callers share a registration and a terminal catch.
    w.buf[0x80] = 0xcc
    w.buf[0x40:0x40+24] = w.buf[:24]
    w.buf[0x58:0x5a] = bytes.fromhex("eb06")
    second = dict(addr=0x1040)
    w.functions[0x1040] = second
    w.starts = sorted(w.functions)
    info = dict(base=w.base, sections=w.sections, notes=[])
    catalog_inputs.annotate_exceptions(info, w.buf, [second, w.functions[w.base]], None, [])
    assert second["cxx"] == w.functions[w.base]["cxx"] and not info["notes"]
    assert func.translate(w, second["addr"]).c
    # A different stub pointing at the same metadata cannot claim ownership.
    w.buf[0x150:0x15a] = w.buf[0x100:0x10a]
    struct.pack_into("<I", w.buf, 0x46, 0x1150)
    other = dict(addr=0x1040)
    catalog_inputs.annotate_exceptions(info, w.buf, [other, w.functions[w.base]], None, [])
    assert "invalid_cxx" in other and "parts" not in other
