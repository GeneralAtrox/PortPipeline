"""Saved UE4 table prefixes and re-encoded dispatch listings from the Top-10 census."""
from struct import pack, unpack
from types import SimpleNamespace

import pytest

from test_pe64 import BASE
from winx64.pe import PE, Section, SparseImage
from winx64.discover import Discovery
from x64.lift import translate

# Root, first instruction in suffix, jump, table, 15 recorded bytes.
CASES = [
    (0x5272e0,0x527480,0x527498,0x52774c,'9a745200b3745200c8745200247552'),
    (0x17d8e80,0x17d8eb6,0x17d8ed4,0x17d9038,'d68e7d01e38e7d01408f7d01eb8e7d'),
    (0x5308e0,0x530a80,0x530a98,0x530d4c,'9a0a5300b30a5300c80a5300240b53'),
]


def fixture(case, fault=None):
    root, start, jump, table, prefix = case
    # The census records the final high byte separately in candidate_rvas.
    values = unpack('<4I', bytes.fromhex(prefix)+bytes([jump>>24]))
    raw = bytearray(b'\xcc'*(table-root+32))
    raw[table-root:table-root+16] = pack('<4I',*values)
    if fault=='foreign':
        raw[table-root+12:table-root+16] = pack('<I',table+24)
    for t in (*values,table+24):
        raw[t-root] = 0xc3
    if jump-start==24:
        suffix = (b'\x48\x8d\x0d'+pack('<i',-start-7)+b'\x48\x8d\x05'
                  +pack('<i',-start-14+int(fault=='base'))+bytes.fromhex('8b8cb9')
                  +pack('<I',table)+bytes.fromhex('4801c1 ffe1'))
        guard = bytes.fromhex('4883ff03')
    else:
        suffix = (bytes.fromhex('ffc8 488d15')+pack('<i',-start-9)
                  +bytes.fromhex('4863c8 450fb7e1 458d4801 8b848a')+pack('<I',table)
                  +bytes.fromhex('4801d0 ffe0'))
        guard = bytes.fromhex('8d48ff 83f903')
        if fault=='source':
            guard = bytes.fromhex('8d48fe 83f903')
        if fault=='bypass':
            guard = bytes.fromhex('7403')+guard
        if fault=='redefined':
            guard = bytes.fromhex('8d48ff 31c0 83f903')
    assert start+len(suffix)==jump+2
    # The real pre-dispatch guards and unwind ends were not saved. Supply
    # an explicit four-entry bound and leave unrelated bytes after the table.
    guard = b'' if fault=='unbounded' else guard+b'\x0f\x87'+pack('<i',jump+2-start)
    raw[:5] = b'\xe9'+pack('<i',start-len(guard)-root-5)
    raw[start-root-len(guard):jump+2-root] = guard+suffix
    pe = PE.__new__(PE)
    pe.base,pe.entry = BASE,root
    pe.sections = [Section('.text',root,root+len(raw),0x60000020)]
    pe.code = [(BASE+root,BASE+root+len(raw))]
    pe.buf = SparseImage(bytes(raw),root+len(raw),[(root,root+len(raw),0)])
    pe.owners = {root:root,table:root,table+24:table+24}
    pe.starts = sorted(pe.owners)
    pe.unwind = {a:SimpleNamespace(end=b) for a,b in zip(pe.starts,[table,table+24,table+32])}
    pe.relocs = pe.callbacks = pe.guard = pe.imports = ()
    pe.exports = pe.landings = {}
    return Discovery(pe),values


@pytest.mark.parametrize('case',CASES)
def test_replay(case):
    d,values = fixture(case)
    root,_,jump,table,_ = case
    f = d.functions[BASE+root]
    assert f.switches == {BASE+jump:sorted(BASE+t for t in values)}
    assert d.tables == set(range(BASE+table,BASE+table+16))
    assert not d.tables.intersection(f.code)
    assert 'default: abort();' in translate(f,threaded=True)


@pytest.mark.parametrize('case',CASES)
@pytest.mark.parametrize('fault',['unbounded','foreign','mismatch'])
def test_reject(case,fault):
    if fault=='mismatch':
        fault = 'source' if case==CASES[1] else 'base'
    d,_ = fixture(case,fault)
    f = d.functions[BASE+case[0]]
    assert not f.switches and not d.tables
    assert f.error=='invalid-encoding'


@pytest.mark.parametrize('fault',['bypass','redefined'])
def test_decrement_must_match_checked_value(fault):
    d,_ = fixture(CASES[1],fault)
    assert not d.tables and d.functions[BASE+CASES[1][0]].error=='invalid-encoding'
