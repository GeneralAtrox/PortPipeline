"""Small PE fixtures for discovery, speculative callbacks and sparse image bounds."""
from struct import pack, pack_into
import pytest

from test_pe64 import BASE, OPT, fixture
from winx64.discover import Discovery
from winx64.pe import PE, SparseImage
from x64.lift import translate
from x64.decode import name


def put(raw, rva, code):
    raw[rva:rva+len(code)] = code


def call(at, dest):
    return b'\xe8'+pack('<i', dest-at-5)


def guarded(clear='31ff', target=0x1020):
    raw = fixture()
    # The first table entry coincides with a chained unwind row.
    code = bytes.fromhex('83f901 7717 488d15')+pack('<i', -0x100c)
    code += bytes.fromhex('8b848a 30100000 4801d0 '+clear+' ffe0')
    put(raw, 0x1000, code)
    raw[0x101c] = raw[0x1020] = raw[0x102b] = 0xc3
    pack_into('<II', raw, 0x1030, target, 0x102b)
    return raw


def thrower(prefix='ba01000000', symbol=b'RaiseException', dll=b'KERNEL32.dll'):
    raw = guarded()
    put(raw, 0x2180, dll+b'\0')
    put(raw, 0x2192, symbol+b'\0')
    put(raw, 0x102b, call(0x102b, 0x1500))
    put(raw, 0x1500, call(0x1500, 0x1600)+b'\xcc')
    put(raw, 0x1600, call(0x1600, 0x1700)+b'\xcc')
    code = bytes.fromhex(prefix)
    code += b'\xff\x15'+pack('<i', 0x2160-0x1700-len(code)-6)+b'\xc3'
    put(raw, 0x1700, code)
    return raw


@pytest.mark.parametrize('prefix', ['ba01000000', '7402 9090 ba01000000', 'ba01000000 488d4203'])
def test_noncontinuable_through_two_wrappers(prefix):
    d = Discovery(PE(thrower(prefix)))
    f = d.functions[BASE+0x1000]
    assert not f.error and f.noreturn == {BASE+0x102b}
    assert not set(f.code) & d.tables and BASE+0x1030 in d.tables
    assert all(d.functions[BASE+r].noreturn for r in (0x1500, 0x1600, 0x1700))
    assert 'switch(' in translate(f)


@pytest.mark.parametrize('args', [
    ('ba00000000',), ('7405 ba01000000',), ('ba01000000 30d2',),
    ('ba01000000 ffd0',), ('ba01000000', b'RaiseException', b'other.dll'),
    ('ba01000000', b'TerminateProcess'), ('7401 c3 ba01000000',),
])
def test_unproven_call_still_falls_into_data(args):
    f = Discovery(PE(thrower(*args))).functions[BASE+0x1000]
    assert f.error == 'noncode-edge' and not f.noreturn


def test_generator_does_not_require_data_as_a_return_pc(tmp_path):
    from test_w64_port import generate
    raw = thrower('', b'ExitProcess')
    # Leave a single bound kernel32 import and no forwarded exports.
    for index in (0, 13):
        pack_into('<II', raw, OPT+112+8*index, 0, 0)
    pack_into('<Q', raw, 0x2148, 0)
    path = tmp_path/'wrapped.bin'
    path.write_bytes(raw)
    out = tmp_path/'out'
    info = generate(path, out)
    assert not info['refused'] and not info['unresolved']
    entries = ''.join(p.read_text() for p in out.glob('entry_*.inc'))
    assert hex(BASE+0x1030)+'ull' not in entries


def test_recursion_and_traps_are_not_a_proof():
    raw = thrower()
    put(raw, 0x1600, call(0x1600, 0x1500)+b'\xcc')
    f = Discovery(PE(raw)).functions[BASE+0x1000]
    assert not f.noreturn and f.error == 'noncode-edge'


def test_real_branch_into_switch_data_stays_invalid():
    raw = thrower('', b'ExitProcess')
    put(raw, 0x1020, bytes.fromhex('eb0e'))
    f = Discovery(PE(raw)).functions[BASE+0x1000]
    assert f.noreturn and f.error == 'noncode-edge'


def test_explicit_and_exception_entries_survive():
    raw = thrower()
    put(raw, 0x1000, bytes.fromhex('7405')+call(0x1002, 0x1500)+b'\xc3')
    raw[0x1010] = raw[0x1030] = 0xc3
    p = PE(raw)
    p.landings[0x1000].add(0x1010)
    f = Discovery(p).functions[BASE+0x1000]
    assert f.noreturn == {BASE+0x1002}
    assert {BASE+0x1007, BASE+0x1010, BASE+0x1030} <= f.code.keys()


def test_scheduled_clear_and_chained_table():
    d = Discovery(PE(guarded()))
    f = d.functions[BASE+0x1000]
    assert not f.error and d.tables == set(range(BASE+0x1030, BASE+0x1038))
    assert list(f.switches.values()) == [[BASE+0x1020, BASE+0x102b]]
    assert name(f.code[BASE+0x1016]) == 'xor'
    assert 'X_XOR' in translate(f)


@pytest.mark.parametrize('clear,target', [('31c0', 0x1020), ('31ff', 0x1100), ('31ff', 0x2100)])
def test_scheduled_clear_rejects_target_clobber_or_foreign_owner(clear, target):
    raw = guarded(clear, target)
    # Strip the chained seed so the intentionally unrecognized bytes are inert.
    pack_into('<I', raw, OPT+112+3*8+4, 12)
    assert not Discovery(PE(raw)).functions[BASE+0x1000].switches


def test_no_guard_for_scheduled_switch():
    raw = guarded()
    put(raw, 0x1000, b'\x90'*5)
    assert not Discovery(PE(raw)).functions[BASE+0x1000].switches


def lea(raw, at, va, following):
    put(raw, at, b'\x48\x8d\x05'+pack('<i', va-at-7)+bytes.fromhex(following))


@pytest.mark.parametrize('rva', [0x1600, 0x1603])
@pytest.mark.parametrize('nested', [False, True])
def test_valid_leaf_and_nonleaf(rva, nested):
    raw = fixture()
    lea(raw, 0x1000, rva, 'ffd0 c3')
    put(raw, rva, (call(rva, 0x1700) if nested else b'')+b'\xc3')
    raw[0x1700] = 0xc3
    d = Discovery(PE(raw))
    assert d.callback(BASE+rva)
    d.drain(None)
    assert (BASE+0x1700 in d.functions) == nested


@pytest.mark.parametrize('use', ['8b0c90 c3', '488b4810 c3', '4801d0 8b08 c3', '488d0c10 8b09 c3', '4889c1 8b1491 c3'])
def test_indexed_data_rejected_even_when_bytes_decode(use):
    raw = fixture()
    lea(raw, 0x1000, 0x1600, use)
    raw[0x1600] = 0xc3
    d = Discovery(PE(raw), lambda f: None)
    assert not d.callback(BASE+0x1600)


def test_spilled_pointer_followed_by_padding_is_not_a_load():
    raw = fixture()
    lea(raw, 0x1000, 0x1600, '488945b7 0f1f00 c3')
    raw[0x1600] = 0xc3
    d = Discovery(PE(raw))
    assert d.callback(BASE+0x1600)


def test_call_next_pop_validates_both_entries():
    raw = fixture()
    lea(raw, 0x1000, 0x1600, 'ffd0 c3')
    put(raw, 0x1600, call(0x1600, 0x1605)+bytes.fromhex('59 4801c1 ffe1'))
    d = Discovery(PE(raw))
    assert d.callback(BASE+0x1600)
    d.drain(None)
    assert {BASE+0x1600, BASE+0x1605} <= d.functions.keys()
    raw[0x1605] = 0xcc
    assert not Discovery(PE(raw)).callback(BASE+0x1600)


def test_unreachable_adjacent_root_cannot_validate_a_self_loop():
    raw = fixture()
    put(raw, 0x14fe, bytes.fromhex('ebfe'))
    d = Discovery(PE(raw))
    assert not d.callback(BASE+0x14fe)


def test_failed_probe_cannot_publish_bytes_calls_or_roots():
    raw = fixture()
    put(raw, 0x1600, call(0x1600, 0x1700)+bytes.fromhex('7401 b801000000 c3'))
    raw[0x1700] = 0xc3
    d = Discovery(PE(raw))
    snapshot = bytes(d.occupied), set(d.functions), set(d.calls), set(d.tables)
    assert not d.callback(BASE+0x1600)
    assert snapshot == (bytes(d.occupied), set(d.functions), d.calls, d.tables)
    assert not d.queue and d.callback(BASE+0x1700)


HIGH = 0x3000f000


def large():
    raw = fixture()+bytearray(0x2000)
    pack_into('<H', raw, 134, 3)
    pack_into('<I', raw, OPT+56, HIGH+0x3000)
    pack_into('<8sIIII12xI', raw, OPT+320, b'.more', 0x3000, HIGH, 0x2000, 0x3000, 0x60000020)
    pack_into('<I', raw, OPT+16, HIGH+0xfff)
    put(raw, 0x3fff, bytes.fromhex('31c0 c3'))
    return raw


def test_separate_zero_width_linker_record_has_no_code():
    raw = large()
    pack_into('<I', raw, OPT+112+3*8+4, 36)
    pack_into('<III', raw, 0x2018, 0x1040, 0x1040, 0x2600)
    raw[0x2600] = 1
    # Original unwind info is at 2020, now occupied by the third row.
    raw[0x2620] = 1
    pack_into('<I', raw, 0x2008, 0x2620)
    pack_into('<I', raw, 0x2040, 0x2620)
    assert PE(raw).starts == [0x1000, 0x1030]
    for rva in (0x1001, 0x2000, HIGH+0x3000):
        pack_into('<II', raw, 0x2018, rva, rva)
        with pytest.raises(ValueError, match='row 2'):
            PE(raw)
    pack_into('<III', raw, 0x2018, 0x1040, 0x1040, 0xfffffff0)
    with pytest.raises(ValueError):
        PE(raw)


def test_large_sparse_image(tmp_path):
    path = tmp_path/'synthetic.bin'
    path.write_bytes(large())
    with PE.open(path) as p:
        assert isinstance(p.buf, SparseImage) and len(p.buf) == HIGH+0x3000
        assert p.word(HIGH+0xfff, 'H') == 0xc031
        assert p.buf[HIGH-1:HIGH+1] == p.buf[-2:] == bytes(2)
        assert p.buf[HIGH+0x1fff:HIGH+0x2002] == bytes(3)
        d = Discovery(p)
        assert len(d.occupied.pages) == 3
        assert d.occupied[HIGH+0xfff:HIGH+0x1002] == bytes((2, 255, 1))
        assert not d.functions[BASE+HIGH+0xfff].error
        with pytest.raises(ValueError):
            p.word(HIGH-1)
        with pytest.raises(ValueError):
            p.buf[:]


@pytest.mark.parametrize('offset,value', [
    (OPT+56, HIGH+1), (OPT+56, 0xffffffff), (OPT+320+20, 0x3001),
    (OPT+320+12, 0x1000), (OPT+112+24, HIGH-8), (OPT+112+32, HIGH),
    (OPT+112+24, HIGH+0x2fff), (0x2008, HIGH+0x3000),
])
def test_large_bounds(offset, value):
    raw = large()
    if offset == OPT+112+32:
        pack_into('<I', raw, offset+4, 16)
    pack_into('<I', raw, offset, value)
    with pytest.raises(ValueError):
        PE(raw)
