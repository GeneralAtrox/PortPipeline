"""Synthetic PE code and data sections. No external PE files needed."""
from pathlib import Path
import struct
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from find_starts import Finder
from winx86.workspace import Workspace

BASE = 0x401000
DATA = BASE + 0x200


def dwords(*values):
    return struct.pack("<%dI" % len(values), *values)


def fixture():
    return bytearray(b"\xcc" * 0x200 + bytes(0x200))


def discover(buf):
    sections = [dict(va=a, rawsize=0x200, vsize=0x200, code=a == BASE, name=name)
                for a, name in [(BASE, ".text"), (DATA, ".rdata")]]
    return Finder(buf, BASE, sections, BASE).run()


def write(buf, offset, code):
    buf[offset:offset+len(code)] = code


@pytest.mark.parametrize("gs", [b"", bytes.fromhex("8b542408 8b4af0 33ca e84e000000")])
def test_handler3_catch_belongs_to_registering_function(gs):
    b = fixture()
    write(b, 0, b"\x68" + dwords(BASE+64) + b"\xc3")
    write(b, 64, gs + b"\xb8" + dwords(DATA) + b"\xe9" + dwords(118-len(gs)))
    b[128] = b[160] = b[192] = 0xc3
    write(b, 512, dwords(0x19930522, 0, 0, 1, DATA+32))
    write(b, 544, dwords(0, 0, 1, 1, DATA+64))
    write(b, 576, dwords(0, 0, 0, BASE+128))
    f = discover(b)
    assert f.parts == {BASE+128: ("catch", BASE)}
    assert BASE+128 not in f.known and f.stubs == {BASE+64}
    ws = Workspace.__new__(Workspace)
    ws.functions = {BASE: {"parts": ["catch"]}}
    assert ws.blockers(BASE, type("Walk", (), {"calls": set()})()) == {"C++ catch block": 1}


@pytest.mark.parametrize("header,top", [(b"", 0xffffffff), (dwords(0xfffffffe, 0, 0xffffffe0, 0), 0xfffffffe),
                                        (dwords(0xffffffcc, 0, 0xffffffe0, 0), 0xfffffffe)])
def test_try_table(header, top):
    b = fixture()
    write(b, 0, b"\x68" + dwords(DATA) + b"\xc3")
    write(b, 512, header + dwords(top, BASE+64, BASE+80, 0, 0, BASE+96))
    b[64] = b[80] = b[96] = 0xc3
    f = discover(b)
    assert f.parts == {BASE+64: ("filter", BASE), BASE+80: ("handler", BASE), BASE+96: ("handler", BASE)}
    assert not f.known.intersection(f.parts)


def test_looping_rdata_cases_cannot_sponsor_themselves():
    b = fixture()
    b[0] = b[64] = 0xc3
    # The two weak cases are seen before the owner. Both loop back to
    # the same bounded dispatch inside it, so reachability is symmetric.
    for off in (32, 48):
        write(b, off, bytes([0xeb, 129-off-2]))
    write(b, 128, bytes.fromhex("40 83e001 ff2485") + dwords(DATA))
    write(b, 512, dwords(BASE+32, BASE+48, BASE+64, BASE+128))
    f = discover(b)
    assert f.ev[BASE+64] == {"pointer"} and f.ev[BASE+128] == {"pointer"}
    assert {BASE+32, BASE+48}.isdisjoint(f.known)
    assert {BASE+32, BASE+48} <= f.body(BASE+128)[0]
    assert DATA not in f.words and DATA+4 not in f.words


def test_switch_owner_keeps_independent_pointer_after_case_replay():
    b = fixture()
    b[0] = 0xc3
    # Calls from the cases first expose the padded end preceding the owner.
    # On replay only the separate pointer can supply the owner's root.
    for off in (32, 48):
        write(b, off, b"\xe8" + dwords(112-off-5) + bytes([0xeb, 129-off-7]))
    write(b, 112, bytes.fromhex("b801000000 c3 8db600000000 8d742600"))
    write(b, 128, bytes.fromhex("40 83e001 ff2485") + dwords(DATA))
    write(b, 512, dwords(BASE+32, BASE+48, BASE+128))
    f = discover(b)
    assert f.ev.get(BASE+128) == {"pointer"}
    assert {BASE+32, BASE+48}.isdisjoint(f.ev)
    assert {BASE+32, BASE+48} <= f.body(BASE+128)[0]


def test_late_rdata_switch_proof_displaces_early_pointer_roots():
    # The pointer-only owner follows both cases. REP MOVSD leaves the masked
    # EAX intact but hides the range from the short discovery hint.
    b = fixture()
    b[0] = b[32] = b[48] = b[64] = 0xc3
    write(b, 128, bytes.fromhex("83e001 f3a5 ff2485") + dwords(DATA))
    write(b, 512, dwords(BASE+32, BASE+48, BASE+64, BASE+128))
    f = discover(b)
    assert f.tables[DATA] == 8
    assert f.body(BASE+128)[0] >= {BASE+32, BASE+48}
    assert not f.known.intersection({BASE+32, BASE+48})
    assert f.ev[BASE+64] == {"pointer"}


@pytest.mark.parametrize("stride,offset,terminated", [(8, 4, True), (12, 4, True), (8, 8, True), (8, 4, False)])
def test_pair_loop_requires_back_edge_slot_and_terminator(stride, offset, terminated):
    b = fixture()
    write(b, 0, b"\xc7\x45\xfc" + dwords(DATA) + bytes.fromhex(
        f"eb09 8b45fc 83c0{stride:02x} 8945fc 8b4dfc 833900 740a 7506 8b4dfc ff51{offset:02x} ebe5 c3"))
    # End of the loop jumps to the cursor increment. One unreferenced
    # neighbour before each target means a pointer alone cannot sponsor it.
    write(b, 128, (b"\x40"*13 + b"\xc2\0\0")*3)
    write(b, 512, dwords(DATA+64, BASE+144, DATA+68, BASE+160, 0, int(not terminated)))
    write(b, 576, b"one\0two\0")
    f = discover(b)
    assert (BASE+144 in f.ev) == (stride == 8 and offset == 4 and terminated)


def test_escaping_argument_block():
    b = fixture()
    write(b, 0, bytes.fromhex("e81b000000 c3"))
    write(b, 32, b"\xc7\x45\xf8" + dwords(BASE+144) + b"\xc7\x45\xfc" + dwords(BASE+160)
          + bytes.fromhex("8d45f8 50 ffd1 c3"))
    write(b, 128, (b"\x40"*13 + b"\xc2\0\0")*3)
    assert discover(b).ev[BASE+144] >= {"argument-block"}
    write(b, 50, b"\xc3")
    assert BASE+144 not in discover(b).ev


def test_software_int_is_a_terminal_port_fault(monkeypatch):
    from x86core import decode_bits, func
    from x86core.workspace import Workspace as Core
    ws = Core.__new__(Core)
    ws.base, ws.buf = BASE, bytes.fromhex("cd06 40 c3")
    ws.sections = [dict(va=BASE, vsize=4, rawsize=4)]
    ws.functions, ws.starts = {BASE: {}}, [BASE]
    monkeypatch.setattr(decode_bits, "PORT", False)
    assert not func.translate(ws, BASE).c
    monkeypatch.setattr(decode_bits, "PORT", True)
    r = func.translate(ws, BASE)
    assert "xb_trap(c, 0x401000u, 6u); return;" in r.c
    assert set(r.walk.insns) == {BASE}


def test_earlier_adjacent_block_does_not_clip_own_entry():
    from types import SimpleNamespace
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "x86_core/tools"))
    import kit_catalog
    w = SimpleNamespace(insns={a: SimpleNamespace(size=2) for a in (4, 6, 8)}, inlined={})
    assert kit_catalog.ranges(w, 6) == [[4, 6], [6, 10]]


@pytest.mark.parametrize("scale,field", [(12, 8), (12, 4), (16, 8)])
def test_relocated_record_index(scale, field):
    b = fixture()
    write(b, 0, bytes.fromhex(f"6bc0{scale:02x} 8b4dfc 8b5108 ff5402{field:02x} c3"))
    write(b, 128, (b"\x40"*13 + b"\xc2\0\0") + bytes.fromhex("558bec5dc3"))
    write(b, 512, dwords(12, 13, DATA+32))
    write(b, 544, dwords(0, 0, 0, 0, 0, BASE+144))
    sections = [dict(va=a, rawsize=512, code=a == BASE) for a in (BASE, DATA)]
    relocs = [DATA+8, DATA+52]
    f = Finder(b, BASE, sections, BASE, relocs).run()
    assert (BASE+144 in f.ev) == (scale == 12 and field == 8)
    assert BASE+144 not in Finder(b, BASE, sections, BASE, relocs[:1]).run().ev

@pytest.mark.parametrize("gap,slot,ok", [("8915", 0, True), ("31c0", 0, False), ("8915", 4, False)])
def test_register_callback_slot(gap, slot, ok):
    b = fixture()
    write(b, 0, bytes.fromhex("e81b000000 ff15") + dwords(DATA) + b"\xc3")
    middle = bytes.fromhex(gap) + (dwords(DATA+8) if gap == "8915" else b"")
    write(b, 32, b"\xb8" + dwords(BASE+144) + middle + b"\xa3" + dwords(DATA+slot) + b"\xc3")
    write(b, 128, (b"\x40"*13 + b"\xc2\0\0")*2)
    assert (BASE+144 in discover(b).ev) == ok


@pytest.mark.parametrize("bad", ["", "class", "slot", "mask", "base"])
@pytest.mark.parametrize("wait", ["", "9b "])
def test_two_xlat_descriptor_tails(bad, wait):
    # Independent frame, descriptor layout, remap ordering and tail addresses.
    b = fixture()
    write(b, 0, b"\xba" + dwords(DATA) + bytes.fromhex("eb19"))
    pre = bytes.fromhex("55 8bec 83c4d0 53 " + wait + "d97dfc 83f800 7405 e8")
    write(b, 32, pre + dwords(80-32-len(pre)-4) + b"\xc3")
    write(b, 80, bytes.fromhex("807a0200 7501 c3 66bb0100 66895df8 d96df8 bb") + dwords(DATA+128)
          + bytes.fromhex("d9e5 8955f4 " + wait + "dd7df0 c645ec00 d9c9 8a4df1 d9e5 dd7df0 d9c9 8a6df1 "
                          "d0e5 d0fd d0c5 8ac5 240f d7 8ae0 d0e1 d0f9 d0c1 8ac1 "
                          + ("2407" if bad == "mask" else "240f") + " d7 d0e4 d0e4 0ac4 0fbec0 83e101 "
                          + ("8bd9" if bad == "base" else "8bda") + " 03d8 83c320 ff23"))
    write(b, 256, bytes.fromhex("d9c9 ddd8 c3"))
    write(b, 544, dwords(*([BASE+256, BASE+258]*8)))
    write(b, 640, bytes([0, 12, 8, 4]*4))
    if bad == "slot":
        write(b, 556, dwords(DATA))
    if bad == "class":
        b[648] = 16
    f = discover(b)
    assert {a for a, e in f.ev.items() if "xlat-tail" in e} == (set() if bad else {BASE+256, BASE+258})


def test_named_gap_is_a_port_root_only():
    # A CRT initializer table: its functions have no caller or neighbour.
    b = fixture()
    b[0] = 0xc3
    write(b, 128, (b"\x40"*13 + b"\xc2\0\0")*2)
    write(b, 512, dwords(0, BASE+144, 0))
    assert BASE+144 not in discover(b).ev
    f = Finder(bytes(b), BASE, discover(b).sections, BASE)
    f.named_gaps = True
    assert f.run().ev[BASE+144] == {"pointer", "named-gap"}


def test_named_gap_excludes_inline_code_pointer_table():
    b = fixture()
    b[0] = 0xc3
    write(b, 128, b"\x40"*13 + b"\xc2\0\0")
    # The first table word decodes as RET, even though this is data.
    write(b, 144, dwords(BASE+0xc3, BASE+0x41, BASE+0x42))
    write(b, 512, dwords(0, BASE+144, 0))
    f = Finder(bytes(b), BASE, discover(b).sections, BASE)
    f.named_gaps = True
    assert BASE+144 not in f.run().ev


@pytest.mark.parametrize("wanted", [False, True])
def test_discover_passes_named_gaps_on(monkeypatch, wanted):
    import find_starts
    from test_mapping import module
    from winx86 import pe
    x, img = pe.load(bytes(module()))
    monkeypatch.setattr(Finder, "run", lambda self, *args: self.named_gaps)
    assert find_starts.discover(x, img, named_gaps=wanted) is wanted
