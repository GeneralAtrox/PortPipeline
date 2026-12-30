"""Synthetic x64 scope, compressed exception maps and funclet entry points."""
from struct import pack_into
import pytest
from test_pe64 import fixture, PE, Discovery, BASE, translate
from winx64.eh import Cursor


def image():
    buf = fixture()
    # Replace CHAININFO with a separate function and language data on its owner.
    buf[0x2030] = 1
    buf[0x2020] = 9
    pack_into('<II',buf,0x2024,0x1500,0x2500)
    return buf


def owned(buf, kind):
    pe = PE(buf)
    assert pe.handlers[0x1000].kind == kind
    assert pe.owners[0x1030] == 0x1000 and pe.funclets == 1
    d = Discovery(pe)
    assert BASE+0x1030 not in d.functions
    f = d.functions[BASE+0x1000]
    assert BASE+0x1030 in f.code
    assert 'case 0x140001030ull:' in translate(f)


def test_fh3_unwind_and_catch():
    buf = image()
    pack_into('<5I',buf,0x2500,0x19930522,1,0x2600,1,0x2620)
    pack_into('<iI',buf,0x2600,-1,0x1030)
    pack_into('<5I',buf,0x2620,0,0,1,1,0x2640)
    pack_into('<I',buf,0x264c,0x1030)
    owned(buf,'fh3')


@pytest.mark.parametrize('tail,landings', [('c3', {0x1010}), ('31c0 c3', set())])
def test_fh3_returned_continuation(tail, landings):
    buf = image()
    pack_into('<5I', buf, 0x2500, 0x19930522, 0, 0, 1, 0x2620)
    pack_into('<5I', buf, 0x2620, 0, 0, 1, 1, 0x2640)
    pack_into('<I', buf, 0x264c, 0x1030)
    buf[0x1010] = 0xc3
    # Catch returns the address of an otherwise unreachable block in its owner.
    code = bytes.fromhex('488d05 d9ffffff ' + tail)
    buf[0x1030:0x1030+len(code)] = code
    pe = PE(buf)
    assert pe.landings[0x1000] == landings
    f = Discovery(pe).functions[BASE+0x1000]
    assert (BASE+0x1010 in f.entries) == bool(landings)
    assert ('case 0x140001010ull:' in translate(f)) == bool(landings)


@pytest.mark.parametrize('mode',[1,2,3])
def test_fh4_cleanup_vs_direct_destructor(mode):
    buf = image()
    pack_into('<BII',buf,0x2500,8,0x2600,0)
    pack_into('<BBIB',buf,0x2600,2,(4|mode)<<1,0x1030,8)
    if mode == 3:
        owned(buf,'fh4')
    else:
        assert PE(buf).funclets == 0


def test_fh4_catch_with_continuation():
    buf = image()
    pack_into('<BII',buf,0x2500,16,0x2600,0)
    pack_into('<4BI',buf,0x2600,2,0,2,4,0x2620)
    pack_into('<BBIB',buf,0x2620,2,16,0x1030,10)
    owned(buf,'fh4')


@pytest.mark.parametrize('raw,x',[
    ('fe',127),('0102',128),('030002',16384),('07000002',2097152),('0fffffffff',0xffffffff)])
def test_fh4_uint(raw,x):
    p = PE(fixture())
    p.buf = p.buf[:0x2600]+bytes.fromhex(raw)+p.buf[0x2610:]
    assert Cursor(p,0x2600).uint() == x


def test_scope_and_gs_wrapper():
    buf = image()
    pack_into('<I',buf,0x2014,0x2040)
    buf[0x2040] = 1
    pack_into('<5I',buf,0x2028,1,0x1000,0x1005,0x1030,0)
    buf[0x1500:0x1509] = bytes.fromhex('488bc4488958084889')
    assert PE(buf).handlers[0x1000].gs
    owned(buf,'c_scope_table')


def test_gcc_lsda_landing_pad():
    buf = image()
    buf[0x2028:0x2030] = bytes.fromhex('ffff010400051000')
    buf[0x1010] = 0xc3
    pe = PE(buf)
    assert pe.handlers[0x1000].kind == 'gcc_lsda'
    assert pe.landings[0x1000] == {0x1010}
    assert BASE+0x1010 in Discovery(pe).functions[BASE+0x1000].code


def test_truncated_language_data_keeps_independent_root():
    buf = image()
    pack_into('<I',buf,0x2028,0x2ffd)
    pe = PE(buf)
    assert pe.handlers[0x1000].kind == 'unknown'
    assert pe.owners[0x1030] == 0x1030


def test_stream_and_eager_same():
    pe = PE(fixture())
    results = {}
    def save(f):
        results[f.start] = tuple(f.code)
    d = Discovery(pe,save)
    assert results == {a:tuple(f.code) for a,f in Discovery(pe).functions.items()}
    assert not any(f.code for f in d.functions.values())
