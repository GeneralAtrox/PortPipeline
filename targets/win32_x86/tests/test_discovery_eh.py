"""Positive inline data evidence, adjacent and shared registration records."""
import struct

from test_owned_parts import BASE, DATA, discover, dwords, fixture, write
from test_mapping import OPT, module, pe


def test_duplicate_blank_sections_keep_entropy_gate():
    b = module()
    for i, flags in enumerate((0x40000040, 0x60000020)):
        s = OPT+224+40*i
        b[s:s+8] = bytes(8)
        struct.pack_into("<I", b, s+36, flags)
    b[1024:] = bytes(range(256))*2
    assert "encrypted" in pe.packed(pe.parse(b))


def prolog(table):
    return (bytes.fromhex("558bec6aff68") + dwords(table) + b"\x68" + dwords(BASE+384)
            + bytes.fromhex("64a1000000005064892500000000c3"))


def test_boundaries_and_shared_cleanup():
    b = fixture()
    write(b, 0, prolog(DATA))
    write(b, 64, prolog(DATA+12))
    b[128] = b[144] = b[384] = 0xc3
    write(b, 512, dwords(0xffffffff, 0, BASE+128, 0xffffffff, 0, BASE+144,
                         0xffffffff, 0, BASE+128))
    write(b, 600, dwords(BASE+64))
    g = discover(b)
    assert g.parts[BASE+144] == ("handler", BASE+64)
    assert {r[-1] for r in g.rows() if r[0] == BASE+128} == {hex(BASE), hex(BASE+64)}


def test_inline_scope_and_invalid_filter():
    b = fixture()
    write(b, 0, prolog(BASE+256))
    write(b, 256, dwords(0xffffffff, 0, BASE+128))
    b[128] = b[384] = 0xc3
    g = discover(b)
    assert BASE+256 not in g.known and g.parts[BASE+128] == ("handler", BASE)
    write(b, 0, prolog(DATA))
    write(b, 512, dwords(0xffffffff, DATA+64, BASE+128))
    g = discover(b)
    assert not g.parts and g.invalid_scopes[BASE+5]["owner"] == BASE
    assert g.rows()


def test_directinput_requires_guid_type_stride_and_no_independent_entry():
    b = fixture()
    write(b, 0, b"\x68" + dwords(BASE+128) + b"\xc3")
    write(b, 512, bytes.fromhex("208272553cd3cf11bfc7444553540000"))
    for k in range(3):
        write(b, 128+16*k, dwords(DATA, k, 0x8000000c + 256*k, 0))
    assert BASE+128 in discover(b).literals
    b[148] = 2
    assert BASE+128 not in discover(b).literals
    b[148] = 1
    write(b, 5, b"\xe8" + dwords(118) + b"\xc3")
    assert "call" in discover(b).ev[BASE+128]


def test_gap_call_needs_independent_helper_and_scope():
    from winx86 import registration
    b = fixture()
    for off, table, handler in ((0, DATA, 192), (128, DATA+32, 208)):
        write(b, off, b"\x6a\x08\x68" + dwords(table) + b"\xe8" + dwords(256-off-12) + b"\xc3")
        write(b, table-BASE, dwords(0xfffffffe, 0, 0xffffffd8, 0, 0xfffffffe, 0, BASE+handler))
        b[handler] = 0xc3
    write(b, 256, b"\x68" + dwords(BASE+384) + registration.EH4_HELPER + dwords(DATA+80)
          + registration.EH4_END)
    b[384] = 0xc3
    write(b, 64, b"\xe8" + dwords(59) + b"\xc3")
    g = discover(b)
    assert "seh-frame" in g.ev[BASE+128] and g.parts[BASE+208] == ("handler", BASE+128)
    write(b, 512+32+24, dwords(DATA))
    assert BASE+128 not in discover(b).ev


def test_inline_vftable_requires_relocated_destructor_back_reference():
    b = fixture()
    b[0] = b[384] = 0xc3
    write(b, 64, dwords(BASE+128))
    write(b, 128, bytes.fromhex("f644240401568bf1c706") + dwords(BASE+64) + bytes.fromhex("740756e8")
          + dwords(384-128-22) + bytes.fromhex("598bc65ec20400"))
    t = discover(b).t
    relocs = {BASE+64, BASE+138}
    assert t.deleting_destructor(BASE+64, relocs) == BASE+128
    assert not t.deleting_destructor(BASE+64, {BASE+64})
    b[138] += 4
    assert not discover(b).t.deleting_destructor(BASE+64, relocs)
