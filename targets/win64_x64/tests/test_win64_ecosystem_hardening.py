"""Regressions for real-world exception directories and bounded switches."""
from struct import pack, pack_into
import pytest

from test_pe64 import BASE, OPT, fixture
from winx64.discover import Discovery
from winx64.pe import PE


def directory(*rows):
    raw = fixture()
    pack_into('<II', raw, OPT+112+3*8, 0x2500, len(rows)*12)
    for j, row in enumerate(rows):
        pack_into('<III', raw, 0x2500+12*j, *row)
    return raw


ROOT = (0x1000, 0x1030, 0x2020)
CHAIN = (0x1030, 0x1040, 0x2030)
PAD = (0, 0, 0xffffffff)


def test_unordered_chained_rows_and_nonzero_padding():
    raw = directory(PAD, CHAIN, PAD, ROOT, PAD)
    pe = PE(raw)
    assert pe.starts == [0x1000, 0x1030]
    assert pe.owners == {0x1000: 0x1000, 0x1030: 0x1000}
    assert [pe.unwind[a].row for a in pe.starts] == [3, 1]
    assert pe.buf[0x2500:0x2540] == raw[0x2500:0x2540]
    assert PE(directory(PAD, PAD)).starts == []


@pytest.mark.parametrize('row', [ROOT, (0x1000, 0x1001, 0x2020), (0x102f, 0x1040, 0x2020)])
def test_reject_duplicate_and_overlapping_ranges(row):
    with pytest.raises(ValueError, match=r'rows (1 and 3|3 and 1)'):
        PE(directory(PAD, row, PAD, ROOT))


@pytest.mark.parametrize('row', [(0, 0x1030, 0x2020), (0x1000, 0, 0x2020),
                                 (0x1030, 0x1030, 0x2020), (0x1030, 0x2001, 0x2020),
                                 (0x1000, 0x1030, 0xffffffff)])
def test_bad_bounds_or_unwind_rva(row):
    with pytest.raises(ValueError, match='row 1'):
        PE(directory(PAD, row))


def test_chain_must_match_full_record():
    raw = directory(CHAIN, PAD, ROOT)
    pack_into('<I', raw, 0x203c, 0x102f)
    with pytest.raises(ValueError, match='chain at row 0'):
        PE(raw)


def dispatch(prefix, targets=range(0x1070, 0x1078), consume=None, jump='ffe0'):
    raw = directory((0x1000, 0x1080, 0x2020), (0x1100, 0x1104, 0x2020))
    raw[0x1000:0x1080] = b'\xc3'*128
    raw[0x1100:0x1104] = bytes.fromhex('4889c8 c3')
    code = bytearray.fromhex(prefix)
    # Each unsigned guard defaults to a RET. Calls are indirect.
    for j in range(len(code)-1):
        if code[j] in (0x77, 0x73) and code[j+1] == 0:
            code[j+1] = 0x60-j-2
    code += bytes.fromhex('488d0d') + pack('<i', 0x2600-0x1000-len(code)-7)
    code += bytes.fromhex('48630481 4801c8'+jump)
    raw[0x1000:0x1000+len(code)] = code
    for j, t in enumerate(targets):
        pack_into('<i', raw, 0x2600+4*j, t-0x2600)
    return Discovery(PE(raw), consume)


@pytest.mark.parametrize('prefix', [
    '80e307 3cbf 7700 ffd1 0fb6c3',  # BL survives the call, AL does not
    '83e707 3cbf 7700 ffd1 89f8',
    '83e007 89c3 89d8',
    '83e007 3dbf000000 7700',
    '89d0 83fa07 7700',
    '83ff07 7700 89f8',
    '83f808 7300 4898',
    '0fb6c2 3c07 7700',
    '803907 7700 0fb601',
    '833907 4889d3 7700 8b01',  # GCC schedules moves and padding around JA
    '833907 7700 6690 48 8913 8b01',
    '440fb6c2 4c89c7 ffd1 4080ff07 7700 89f8',  # zero-extended through a copy
    '39d0 7705 83f803 7300 83f807 7700',  # the smaller guard can be skipped
    '3c07 7700',  # extended before the trail
    '89d0 4889442440 83fa07 7700 31c0 488b442440',  # reloaded from its spill
    '0fb6c2 89c3 80fb07 7700',  # guarded through a later copy
    '89d0 eb00 83fa07 7700',  # copied before a join
])
def test_eight_entry_table_in_rdata(prefix):
    d = dispatch(prefix)
    assert d.tables == set(range(BASE+0x2600, BASE+0x2620))
    assert list(d.functions[BASE+0x1000].switches.values()) == [
        list(range(BASE+0x1070, BASE+0x1078))]


@pytest.mark.parametrize('prefix', [
    '89d0 31d2 83fa07 7700', '83fa07 7700', '83f807 7700 ffd1', '83f807 7700 89d0',
    '83f807 7700 0fa2', '83f807 7700 b401', '80e007',
    '83f807 7700 0fb6c3', '803907 7700 0fb602', '83f807 7700 48f7e2',
    '832907 7700 8b01',  # SUB overwrites the checked slot
    '833907 7700 ffd1 8b01', '833907 7700 488911 8b01', '833907 7700 4889d1 8b01',
    '8b01 3c07 7700', '89d0 4889442440 83fa07 7700 894c2440 488b442440',
])
def test_no_bound_from_unrelated_or_clobbered_index(prefix):
    d = dispatch(prefix)
    assert not d.tables and not d.functions[BASE+0x1000].switches


@pytest.mark.parametrize('stream', [False, True])
def test_switch_in_rdata_cannot_target_instruction_interior(stream):
    with pytest.raises(ValueError, match='incompatible instruction boundary'):
        dispatch('83e001', (0x1001, 0x1070), (lambda f: None) if stream else None)


def test_switch_target_in_other_owners_instruction():
    with pytest.raises(ValueError, match='incompatible instruction boundary'):
        dispatch('83e001', (0x1101, 0x1070), None)


@pytest.mark.parametrize('jump', [
    'd9ee 660f28d8 4889542440 31d2 4d85d2 ffe0',  # x87, vector, spill, zero and TEST after ADD
    '488d15f0ffffff 4531c0 ffe0',
])
def test_work_scheduled_after_the_destination(jump):
    d = dispatch('83e007', jump=jump)
    assert d.tables == set(range(BASE+0x2600, BASE+0x2620))


@pytest.mark.parametrize('jump', ['4801d0 ffe0', '480fc8 ffe0', 'ffd1 ffe0'])
def test_destination_changed_after_the_table(jump):
    d = dispatch('83e007', jump=jump)
    assert not d.tables and not d.functions[BASE+0x1000].switches


def full_byte(count):
    return [0x1070+j%8 for j in range(count)]


@pytest.mark.parametrize('prefix', ['0fb602', '0fb6c2', '0fb602 90 4889d3'])
def test_every_byte_value_has_a_case(prefix):
    d = dispatch(prefix, full_byte(256))
    assert d.tables == set(range(BASE+0x2600, BASE+0x2a00))


@pytest.mark.parametrize('prefix,targets', [
    ('0fb602', full_byte(255)),  # one entry leaves the function
    ('0fb702', full_byte(256)),
    ('0fb602 89d0', full_byte(256)),
    ('0fb602 83c001', full_byte(256)),
])
def test_byte_index_needs_a_whole_table(prefix, targets):
    d = dispatch(prefix, targets)
    assert not d.tables and not d.functions[BASE+0x1000].switches
