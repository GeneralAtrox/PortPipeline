"""Regression cases for cold error paths, CRT ownership and narrow GCC switches."""
import struct

import pytest

from test_owned_parts import BASE, DATA, Finder, Workspace, discover, dwords, fixture, write
from winx86 import registration, terminal
from x86core import func


def workspace(b, starts=(0,)):
    ws = Workspace.__new__(Workspace)
    ws.buf, ws.base = b, BASE
    ws.info = {"platform": "win32_x86"}
    ws.sections = [dict(va=BASE, vsize=512, rawsize=512, code=True, flags=0x60000020),
                   dict(va=DATA, vsize=512, rawsize=512, code=False, flags=0x40000040)]
    ws.starts = [BASE+i for i in starts]
    ws.functions = {a: {} for a in ws.starts}
    ws.imports, ws.eh_imports = {}, {DATA+64: "_CxxThrowException"}
    return ws


@pytest.mark.parametrize("code", ["3c01 0fb6c0", "0fb600 3c01 89c2"])
def test_byte_switch_requires_zero_extension(code):
    b = fixture()
    b[32] = b[48] = b[64] = 0xc3
    write(b, 512, dwords(BASE+32, BASE+48))
    body = bytes.fromhex(code+" 7707 ff2485") + dwords(DATA) + b"\xc3"
    write(b, 0, body)
    ws = workspace(b)
    r = func.translate(ws, BASE)
    assert r.c and list(r.walk.table_sizes.values()) == [2]
    assert {BASE+32, BASE+48}.isdisjoint(discover(b).known)
    # Independent path bypasses MOVZX or reaches JA with unrelated flags.
    write(b, 0, b"\x74" + bytes([len(body)-10]) + body)
    assert not func.walk(ws, BASE, checked=False).table_sizes


def test_cached_stack_byte_requires_live_check(monkeypatch):
    b = fixture()
    write(b, 0, bytes.fromhex("0fb66c2420 89eb 31ed 89de 807c242001 7707 ff24b5") + dwords(DATA) + b"\xc3")
    write(b, 32, bytes.fromhex("40 e9") + struct.pack("<i", 11-38))
    b[48] = 0xc3
    write(b, 512, dwords(BASE+32, BASE+48))
    monkeypatch.setattr(func, "PORT", True)
    r = func.translate(workspace(b), BASE)
    assert r.c and "esi >= 2u" in r.c and "xb_bad_dispatch" in r.c
    assert {BASE+32, BASE+48}.isdisjoint(discover(b).known)


@pytest.mark.parametrize("gs", [False, True])
def test_bnd_seh4_helper(gs):
    b = fixture()
    write(b, 0, b"\x6a\x18\x68"+dwords(DATA)+b"\xe8"+dwords(128-12))
    suffix = registration.EH4_GS_END if gs else registration.EH4_END
    code = (b"\x68"+dwords(BASE+224)+registration.EH4_HELPER+dwords(DATA+64)
            +suffix[:-1]+b"\xf2\xc3")
    write(b, 128, code)
    assert registration.read(b, BASE, BASE) == (BASE+2, DATA, BASE+224, BASE+128)
    assert registration.cookie(b, BASE, BASE+2, BASE+128) == DATA+64
    b[128+len(code)-1] = 0xcb
    assert registration.read(b, BASE, BASE) is None


def test_throw_wrapper_before_table(monkeypatch):
    monkeypatch.setattr(func, "PORT", True)
    b = fixture()
    write(b, 0, bytes.fromhex("83f800 7707 ff2485")+dwords(BASE+17))
    write(b, 12, b"\xe8"+dwords(64-17)+dwords(BASE+32))
    b[32] = 0xc3
    write(b, 64, b"\x50\xe8"+dwords(96-70)+b"\xc3")
    write(b, 96, b"\xff\x25"+dwords(DATA+64))
    ws = workspace(b, (0, 64, 96))
    r = func.translate(ws, BASE)
    assert r.walk.terminal == {BASE+12} and BASE+17 not in r.walk.insns
    assert r.c and "xb_trap" in r.c
    write(b, 64, bytes.fromhex("7401 cc c3"))
    assert not terminal.terminal(workspace(b), BASE+64, BASE+17)


def test_filter_abort_and_self_exit(monkeypatch):
    from x86core import decode_bits
    monkeypatch.setattr(decode_bits, 'PORT', True)
    b = fixture()
    ws = workspace(b)
    write(b, 0, b"\xe8"+dwords(59)+bytes.fromhex("8b65e8 c21000"))
    write(b, 64, b"\xe8"+dwords(96-69)+bytes.fromhex("c9 c3"))
    write(b, 96, bytes.fromhex("7401 cc cc"))
    assert terminal.terminal(ws, BASE+64, BASE+5)
    b[99] = 0xc3
    assert not terminal.terminal(workspace(b), BASE+64, BASE+5)
    write(b, 96, b"\xff\x15"+dwords(DATA)+b"\x50\xff\x15"+dwords(DATA+4)+b"\xc3")
    ws.eh_imports = {DATA: "GetCurrentProcess", DATA+4: "TerminateProcess"}
    assert not terminal._closed(ws, BASE+96, 0)
    ws.kernel_slots = {DATA, DATA+4}
    assert terminal._closed(ws, BASE+96, 0)
    b[102] = 0x51
    assert not terminal._closed(ws, BASE+96, 0)


def test_cross_string_word_requires_independent_relocations():
    b = fixture()
    write(b, 512, b"Name\0AT\0Austria\0")
    write(b, 560, dwords(DATA, DATA+5, DATA+8))
    from inline_data import string_cells
    refs = {DATA+48, DATA+52, DATA+56}
    f = Finder(b, BASE, workspace(b).sections, BASE, refs)
    words = {DATA+4: 0x544100}
    assert list(string_cells(f, words)) == [DATA+4]
    f.relocs = refs | {DATA+4}
    assert not list(string_cells(f, words))
    f.relocs = refs - {DATA+48}
    assert not list(string_cells(f, words))


def test_replay_requires_exclusive_pointer_evidence():
    from switch_replay import replay
    b = fixture()
    write(b, 0, bytes.fromhex("0fb66c2420 89eb 31ed 89de 807c242001 7707 ff24b5") + dwords(DATA) + b"\xc3")
    write(b, 32, bytes.fromhex("40 e9") + struct.pack("<i", 11-38))
    b[48] = 0xc3
    write(b, 512, dwords(BASE+32, BASE+48))
    ws = workspace(b, (0, 32))
    f = Finder(b, BASE, ws.sections, BASE)
    f.ev[BASE+32].add("pointer")
    f.words = {DATA: BASE+32, DATA+4: BASE+48}
    first = func.walk(ws, BASE, checked=False)
    assert first.blockers
    proof = replay(f, ws, BASE, first)
    assert not proof.blockers and proof.insns[BASE+18].table == [BASE+32, BASE+48]
    assert ws.starts == sorted(ws.functions) == [BASE, BASE+32]
    f.words[DATA+64] = BASE+32
    assert replay(f, ws, BASE, first) is first
    del f.words[DATA+64]
    f.ev[BASE+32].add("call")
    assert replay(f, ws, BASE, first) is first


def test_weak_caller_promotes_existing_weak_callee():
    b = fixture()
    write(b, 0, b"\x68"+dwords(BASE+32)+b"\x68"+dwords(BASE+64)+b"\xc3")
    b[32] = 0xc3
    write(b, 64, b"\xe8"+struct.pack("<i", 32-69)+b"\xc3")
    assert "call" in discover(b).ev[BASE+32]
