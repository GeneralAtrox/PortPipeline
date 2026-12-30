"""Synthetic data-section leaves, import provenance and early SEH3 frames."""
import struct

import pytest

from test_inline_proofs import Finder, Workspace, func, mutable, section
from winx86 import cseg, pe, registration, seh


def candidate(monkeypatch, name="CSEG", body="60 31c0 61 c3", caller="e81b010000 c3"):
    monkeypatch.setattr(mutable, "PORT", True)
    buf = bytearray(b"\xcc"*512)
    code, target = bytes.fromhex(caller), bytes.fromhex(body)
    buf[:len(code)] = code
    buf[0x120:0x120+len(target)] = target
    sections = [section(0x1000, 256), dict(section(0x1100, 256, False), name=name)]
    return Finder(buf, 0x1000, sections, 0x1000).run()


def test_sealed_call_replays_both_sides(monkeypatch):
    f = candidate(monkeypatch)
    ws = Workspace.__new__(Workspace)
    ws.buf, ws.base, ws.sections, ws.imports = f.buf, f.base, f.sections, {}
    ws.functions = {a: dict(source=source, end="%08x" % end)
                    for a, end, _, grade, source, *_ in f.rows() if grade == "proven"}
    ws.starts = sorted(ws.functions)
    assert ws.starts == [0x1000, 0x1120] and f.sec(0x1120) is None
    ws.sealed_leaf = True
    ws.sealed_ends = cseg.verify(ws)
    assert ws.sealed_ends == {0x1120: 0x1125}
    assert all(func.translate(ws, a).c for a in ws.starts)
    ws.buf = b"\xc3"+ws.buf[1:]
    ws.sealed_ends = cseg.verify(ws)
    assert not ws.sealed_ends and not func.translate(ws, 0x1120).c


@pytest.mark.parametrize("kwargs", [
    dict(name=".data"), dict(name=".rdata"), dict(caller="6820110000 c3"),
    dict(body="60 ffe0 61 c3"), dict(body="60 e800000000 61 c3"),
    dict(body="60 7401 b8 61616161 61 c3"), dict(body="00000000 c3"),
    dict(body="60 ff248500110000 61 c3"), dict(body="60 61 90 c3"),
    dict(caller="e81b010000 e818010000 c3"),
])
def test_no_section_promotion_or_partial_leaf(monkeypatch, kwargs):
    assert not any(a >= 0x1100 for a, *_ in candidate(monkeypatch, **kwargs).rows())


def test_name_cells_cannot_sponsor_code():
    base = 0x400000
    data = bytearray(512)
    dirs = [(0, 0)]*16
    dirs[1] = 256, 40
    struct.pack_into("<5I", data, 256, 300, 0, 0, 320, 340)
    struct.pack_into("<I", data, 300, 362)
    data[320:326] = b"x.dll\0"
    data[362:369] = b"\x40\x00Name\0"
    cells = set()
    pe.imports(data, dict(base=base, dirs=dirs), name_cells=cells)
    assert base+360 in cells
    data[:2] = b"\x40\xc3"
    sections = [section(base, 256), section(base+256, 256, False)]
    f = Finder(data, base, sections, 0).run(name_cells=cells)
    assert base not in f.ev
    struct.pack_into("<I", data, 400, base)
    assert base in Finder(data, base, sections, 0).run(name_cells=cells).ev


def test_weak_walk_may_not_straddle_iat_jump():
    buf = bytearray(b"\xcc"*256)
    buf[:8] = bytes.fromhex("b8 ff25 80100000 00 c3")
    f = Finder(buf, 0x1000, [section(0x1000, 256)], 0)
    f.eh_imports = {0x1080: "GetLastError"}
    assert f.flow(0x1000, False)[0] == "overlaps an import thunk"
    assert not f.ins and not any(f.cov)
    assert f.flow(0x1001, False)[0] is None


def test_early_load_keeps_adjacent_owners_separate():
    buf = bytearray(b"\xcc"*512)
    for offset, move in [(0, b""), (64, b"\x8b\x55\x10")]:
        table = 0x1100+12*int(bool(offset))
        prolog = (registration.LOAD+registration.PROLOG+struct.pack("<IBI", table, 0x68, 0x10f0)
                  +b"\x50"+move+registration.SAVE)
        buf[offset:offset+len(prolog)] = prolog
        struct.pack_into("<III", buf, table-0x1000, 0xffffffff, 0, 0x1080+offset)
    frames = registration.index(buf, 0x1000, [(0x1000, 0x1100)])
    assert frames == {0x100b: (0x1100, 0x10f0, 0x1000), 0x104b: (0x110c, 0x10f0, 0x1040)}
    for table, _, owner in frames.values():
        fn = dict(addr=owner, parts=["handler"], exception_parts=[dict(addr=owner+128, kind="handler")])
        assert seh.layout(buf, 0x1000, fn, {0x1100, 0x110c})["table"] == table
    buf[64+23] = 0x65  # mov esp,[ebp+10h] corrupts the frame
    assert not registration.read(buf, 0x1000, 0x1040)


def switch(code, slots, case="c3", entry=0):
    ws = Workspace.__new__(Workspace)
    ws.base, ws.buf, ws.imports = 0x1000, bytearray(b"\xcc"*0x1200), {}
    ws.sections = [section(0x1000, len(ws.buf))]
    ws.starts, ws.functions = [ws.base+entry], {ws.base+entry: {}}
    ws.buf[:len(bytes.fromhex(code))] = bytes.fromhex(code)
    ws.buf[0x80:0x80+len(bytes.fromhex(case))] = bytes.fromhex(case)
    for k, target in enumerate(slots):
        struct.pack_into("<I", ws.buf, 256+4*k, target)
    return ws


def test_repne_scasw_residual_count_and_miss():
    code = "b922000000 bf90100000 f266af ff248d00110000"
    slots = [0x1080]*34
    ws = switch(code, slots)
    w = func.walk(ws, ws.base)
    assert not w.blockers and w.table_sizes == {0x100d: 34}
    for bad in (0, 33):
        ws = switch(code, slots)
        struct.pack_into("<I", ws.buf, 256+4*bad, 0)
        assert func.walk(ws, ws.base).blockers
    for prefix in ("7405 ", "740b ", "740d "):
        ws = switch(prefix+code, slots)
        assert func.walk(ws, ws.base).blockers
    for malformed in ("f366af", "66af", "f26766af"):
        ws = switch(code.replace("f266af", malformed), slots)
        assert func.walk(ws, ws.base).blockers


def test_masked_alignment_requires_zero_high_ecx_on_every_back_edge():
    code = "60 31c9 8a0e 83e003 46 8d0488 ff248500110000"
    for prefix, case, ok in [("", "61c3", True), ("", "b901010000 e979ffffff", False),
                             ("7402", "61c3", False)]:
        ws = switch(code.replace("31c9", prefix+"31c9"), [0x1080]*1024, case)
        ws.sealed_leaf = True
        ws.sections[0].update(name="CSEG", flags=0xc0000040, code=False)
        w = func.walk(ws, ws.base)
        assert (not w.blockers) == ok
        if ok:
            assert w.table_sizes == {0x100c: 1024}
            assert cseg.extent(ws, ws.base, w) == 0x2100


def test_weak_paths_cannot_claim_each_others_operands():
    buf = bytes.fromhex("7401 b8 40404040 c3")
    f = Finder(buf, 0x1000, [section(0x1000, len(buf))], 0)
    assert f.flow(0x1000, False)[0] == "overlap within speculative walk"
    assert not f.ins and not any(f.cov)


def test_import_collision_needs_an_independent_frame():
    buf = bytearray(b"\xcc"*512)
    body = bytes.fromhex("8b442404 83c001 c20400")
    buf[16:16+len(body)] = body
    struct.pack_into("<I", buf, 256, 0x1010)
    sections = [section(0x1000, 256), section(0x1100, 256, False)]
    f = Finder(buf, 0x1000, sections, 0).run(name_cells={0x1100})
    assert f.ev[0x1010] == {"aligned-code"}
    buf[16+7] = 0xc3
    f = Finder(buf, 0x1000, sections, 0).run(name_cells={0x1100})
    assert 0x1010 not in f.ev


def test_signed_byte_dispatch_excludes_zero_and_negative_counts():
    # OR CL,CL / JS return / JZ return / MOV EAX,ECX / SHL EAX,4
    code = "60 31c9 8a0e 08c9 7813 7411 8bc1 c1e004 8bee 83e503 ffa4a800110000 61c3"
    slots = [0]*4 + [0x1080]*508
    for bad in (None, 4, 511):
        ws = switch(code, slots, "61c3")
        ws.sealed_leaf = True
        ws.sections[0].update(name="CSEG", flags=0xc0000040, code=False)
        if bad:
            struct.pack_into("<I", ws.buf, 256+4*bad, 0)
        w = func.walk(ws, ws.base)
        assert (not w.blockers) == (bad is None)
        if not bad:
            assert w.table_first == {0x1015: 4} and w.table_sizes == {0x1015: 512}


def test_aligned_loop_evidence_requires_both_edges():
    from provenance import loop_entry
    for branch, ok in [("75fd", True), ("9090", False)]:
        buf = bytearray(b"\xcc"*256)
        buf[13:20] = bytes.fromhex("eb01 90 49 "+branch+" c3")
        f = Finder(buf, 0x1000, [section(0x1000, len(buf))], 0)
        f.flow(0x100d, True)
        assert loop_entry(f, 0x1010) == ok


def test_reference_executes_the_owned_cleanup(monkeypatch):
    from test_seh_transfer import TARGET, owner
    monkeypatch.syspath_prepend(str(TARGET.parent/"x86_core"))
    from xbref import machine, ops_int
    ws = owner()
    monkeypatch.setattr(func, "PORT", True)
    w = func.walk(ws, ws.base)
    call, = [i for i in w.insns.values() if i.mn == "call"]
    cpu = machine.Machine(bytes(ws.buf), ws.base, bytes(machine.SCR_SIZE+machine.STK_SIZE))
    cpu.reset(machine.Vec([0]*7, 0, [0]*16, [0]*8))
    cpu.fn = machine.Fn(ws.base, w.insns, {}, {})
    assert ops_int._call(cpu, call) == 0x10b0
    assert not cpu.calls and cpu.load(cpu.r[4], 4) == call.addr+call.size
