"""Clang fall-through guards and independently based signed jump tables."""
from struct import pack, pack_into

import pytest

from test_pe64 import BASE
from test_win64_ecosystem_hardening import directory, dispatch
from winx64.discover import Discovery
from winx64.pe import PE
from x64.lift import translate


@pytest.mark.parametrize('prefix', [
    '83f821 7300 83f807 488d742460 7700',  # tighter CMP / LEA / JA
    '83f808 89d6 90 7300',                 # CMP / MOV / NOP / JAE
    '89d0 83ea07 488d742460 7700',         # copied value before SUB
    '89d0 83ea08 90 7300',
    '83f807 90 7700 83e00f',               # guard before wider mask
    '83e00f 83f808 90 7300',               # guard after wider mask
    '83f807 7700 83f820 90 7300',          # later check is looser
])
def test_tightest_preserved_unsigned_bound(prefix):
    d = dispatch(prefix)
    assert d.tables == set(range(BASE+0x2600, BASE+0x2620))
    assert list(d.functions[BASE+0x1000].switches.values()) == [
        list(range(BASE+0x1070, BASE+0x1078))]


@pytest.mark.parametrize('prefix', [
    '83f807 90 7701 90',      # taken edge reaches the same dispatch
    '7406 83f807 90 7700',    # earlier edge skips the guard
    '83f807 d9ee 7700',        # x87 stack operation outside scalar scheduling
    '83f807 f9 7700',           # STC
    '83f807 ffc2 7700',         # INC EDX changes ZF
    '83f808 85d2 7300',         # TEST changes CF
    '83f807 89d0 7700',         # index overwritten
    '83f807 b400 7700',         # AH alias
    '83f807 ffd6 7700',         # unknown callee
    '83e807 90 7700',           # wrapped subtraction result
    '89d0 83ea07 89ca 7700',    # SUB operand clobbered before JA
])
def test_no_stale_guard(prefix):
    d = dispatch(prefix)
    assert not d.tables and not d.functions[BASE+0x1000].switches


def adjacent(prefix='83e003', first=0x1050, neighbor=0x1100, indexed=True):
    """The second offset base has its own unwind entry, not yet walked."""
    raw = directory((0x1000, 0x1080, 0x2020), (0x1100, 0x1140, 0x2020))
    raw[0x1000:0x1140] = b'\xc3'*0x140
    # JA concerns a different byte. Its default path starts with a CALL.
    code = bytes.fromhex('3c01 775c 0fb64106 '+prefix)
    code += bytes.fromhex('488d15')+pack('<i', 0x2600-0x1000-len(code)-7)
    code += bytes.fromhex('48630482 4801d0 ffe0')
    raw[0x1000:0x1000+len(code)] = code
    raw[0x1060:0x1065] = b'\xe8'+pack('<i', 0x1200-0x1065)
    second = bytes.fromhex('488d15')+pack('<i', 0x2608-0x1107)
    if indexed:
        second += bytes.fromhex('89c9 4863048a 4801d0 ffe0')
    raw[0x1100:0x1100+len(second)] = second
    # Rebased incorrectly, the fourth entry lands inside the CALL.
    pack_into('<4i', raw, 0x2600, first-0x2600, 0x1051-0x2600,
              neighbor-0x2608, 0x1061-0x2600)
    return PE(raw)


@pytest.mark.parametrize('stream', [False, True])
def test_mask_is_ceiling_not_object_extent(stream):
    roots = {}
    d = Discovery(adjacent(), (lambda f: roots.update({f.start: f})) if stream else None)
    f = (roots if stream else d.functions)[BASE+0x1000]
    assert not f.error and BASE+0x1060 in f.code
    assert d.tables == set(range(BASE+0x2600, BASE+0x2608))
    assert list(f.switches.values()) == [[BASE+0x1050, BASE+0x1051]]
    assert 'default: abort()' in translate(f)
    assert not d.functions[BASE+0x1100].switches


def test_neighbor_is_not_a_bound_for_an_unguarded_index():
    d = Discovery(adjacent(prefix=''))
    assert not d.tables and not d.functions[BASE+0x1000].switches


@pytest.mark.parametrize('args', [
    {'first': 0x1061},   # real interior in the retained prefix
    {'indexed': False},  # an unrelated LEA is not evidence of a second table
    {'neighbor': 0x1050},  # unrelated offset even with a matching LEA
])
def test_bad_switch_is_not_rescued_by_truncation(args):
    with pytest.raises(ValueError, match='incompatible instruction boundary'):
        Discovery(adjacent(**args))


def test_foreign_case_cannot_become_local_even_at_an_instruction_start():
    for d in (Discovery(adjacent(first=0x1100)), dispatch('83f801 90 7700', (0x1070, 0x1100))):
        assert not d.tables and not d.functions[BASE+0x1000].switches


@pytest.mark.parametrize('second,valid', [
    ('8d43d5', True),          # identical LEA
    ('8d43d6', False),         # changed displacement
    ('8d42d5', False),         # different base
    ('ffc3 8d43d5', False),    # EBX clobbered
    ('b701 8d43d5', False),    # BH clobbered
])
def test_recomputed_checked_offset(second, valid):
    d = dispatch('8d43d5 83f807 7700 '+second+' 4863c0')
    assert bool(d.functions[BASE+0x1000].switches) == valid


def test_checked_offset_remap_does_not_seed_inline_data_as_code():
    raw = directory((0x1000, 0x1080, 0x2020), (0x1080, 0x1090, 0x2030))
    pack_into('<III', raw, 0x2038, 0x1000, 0x1080, 0x2020)
    code = bytes.fromhex('8d43d5 83f807 7758 488d15')+pack('<i', -0x100f)
    code += bytes.fromhex('8d43d5 4863c8 0fb6840a 88100000 8b8c82 80100000 4801d1 ffe1')
    raw[0x1000:0x1000+len(code)] = code
    raw[0x1060:0x1063] = b'\xc3'*3
    pack_into('<II', raw, 0x1080, 0x1061, 0x1062)
    raw[0x1088:0x1090] = bytes([1, 0])*4
    d = Discovery(PE(raw))
    f = d.functions[BASE+0x1000]
    assert d.tables == set(range(BASE+0x1080, BASE+0x1090))
    assert not d.tables.intersection(f.code)
    assert list(f.switches.values()) == [[BASE+0x1061, BASE+0x1062]]
