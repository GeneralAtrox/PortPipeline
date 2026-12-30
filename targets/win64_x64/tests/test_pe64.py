"""Synthetic, non-runnable PE32+ fixtures for metadata and control-flow evidence."""
from pathlib import Path
from struct import pack_into, pack, unpack_from
import sys
import pytest

TARGET = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TARGET/'translator'), str(TARGET.parent/'x64_core/translator')]
from winx64.pe import PE
from winx64.discover import Discovery
from x64.lift import translate

BASE = 0x140000000
OPT = 0x98


def fixture():
    buf = bytearray(0x3000)
    buf[:2] = b'MZ'
    pack_into('<I', buf, 60, 128)
    pack_into('<4sHH12xHH', buf, 128, b'PE\0\0', 0x8664, 2, 240, 0x22)
    pack_into('<H14xI4xQII', buf, OPT, 523, 0x1000, BASE, 4096, 512)
    pack_into('<II', buf, OPT+56, len(buf), 4096)
    pack_into('<I', buf, OPT+108, 16)
    for j, (name, flags) in enumerate(((b'.text', 0x60000020), (b'.rdata', 0x40000040))):
        pos = (j+1)*4096
        pack_into('<8sIIII12xI', buf, OPT+240+j*40, name, 4096, pos, 4096, pos, flags)
    for index, addr, n in [(3, 0x2000, 24), (5, 0x2060, 12), (9, 0x20a0, 40),
                           (1, 0x2100, 40), (13, 0x2200, 64), (0, 0x2300, 128),
                           (10, 0x2400, 148)]:
        pack_into('<II', buf, OPT+112+8*index, addr, n)
    pack_into('<6I', buf, 0x2000, 0x1000, 0x1030, 0x2020, 0x1030, 0x1040, 0x2030)
    buf[0x2020] = 1
    pack_into('<4B2H3I', buf, 0x2030, 33, 2, 1, 0, 0x1202, 0, 0x1000, 0x1030, 0x2020)
    pack_into('<IIHH', buf, 0x2060, 0x2000, 12, 0xa080, 0)
    pack_into('<Q', buf, 0x2080, BASE+0x1100)
    pack_into('<4QII', buf, 0x20a0, BASE+0x2080, BASE+0x2088, BASE+0x2090, BASE+0x20d0, 4, 0)
    pack_into('<Q', buf, 0x20d0, BASE+0x1200)
    pack_into('<5I', buf, 0x2100, 0x2140, 0, 0, 0x2180, 0x2160)
    pack_into('<QQ', buf, 0x2140, 0x2190, (1 << 63)+7)
    buf[0x2180:0x2186] = b'x.dll\0'
    buf[0x2192:0x2196] = b'abc\0'
    pack_into('<5I', buf, 0x2200, 1, 0x2180, 0, 0x2260, 0x2140)
    pack_into('<6I', buf, 0x2310, 5, 2, 1, 0x2330, 0x2340, 0x2348)
    pack_into('<II', buf, 0x2330, 0x1300, 0x2350)
    pack_into('<I', buf, 0x2340, 0x2192)
    buf[0x2350:0x2356] = b'y.abc\0'
    pack_into('<I', buf, 0x2400, 148)
    pack_into('<QQI', buf, 0x2480, BASE+0x24a0, 1, 0x10000500)
    pack_into('<I', buf, 0x24a0, 0x1400)
    buf[0x1000:0x1006] = bytes.fromhex('e8 fb040000 c3')
    for a in (0x1030, 0x1100, 0x1200, 0x1300, 0x1400, 0x1500):
        buf[a] = 0xc3
    return buf


def test_metadata_and_evidence():
    p = PE(fixture())
    assert p.imports == [('x.dll', 'abc', 0x2160), ('x.dll', 7, 0x2168)]
    assert p.delay == [('x.dll', 'abc', 0x2260), ('x.dll', 7, 0x2268)]
    assert p.exports == {5: 0x1300, 6: 'y.abc', 'abc': 0x1300}
    assert p.callbacks == [0x1200] and p.tls == (pack('<Q', BASE+0x1100), 4, 0x2090)
    assert unpack_from('<Q', p.relocated(BASE+4096), 0x2080)[0] == BASE+0x2100
    d = Discovery(p)
    assert {a-BASE: f.evidence for a, f in d.functions.items()} == {
        0x1000: 'pdata', 0x1100: 'dir64', 0x1200: 'tls', 0x1300: 'export',
        0x1400: 'cfg', 0x1500: 'call'}
    assert BASE+0x1030 in d.functions[BASE+0x1000].code
    assert p.unwind[0x1030].codes == b'\x02\x12'


@pytest.mark.parametrize('at,fmt,v', [
    (0, 'H', 0), (132, 'H', 332), (OPT, 'H', 267), (OPT+108, 'I', 100),
    (OPT+112+24, 'I', 0x2ff8), (0x2064, 'I', 7), (0x2068, 'H', 0x3080),
    (0x2038, 'I', 0x1030), (0x2030, 'B', 41), (0x20d0, 'Q', 0x1000),
    (0x2100, 'I', 0x2fff), (0x2200, 'I', 0), (0x2348, 'H', 2),
    (0x2488, 'Q', 100000), (0x2000, 'I', 0x2000)])
def test_bad_metadata(at, fmt, v):
    buf = fixture()
    pack_into('<'+fmt, buf, at, v)
    with pytest.raises(ValueError):
        PE(buf)


@pytest.mark.parametrize('gcc,into_base', [(False, False), (True, False), (True, True)])
def test_switch_in_text(gcc, into_base):
    buf = fixture()
    code = bytes.fromhex('83 f9 01 77 17 48 8d 15')+pack('<i', (0x1028 if gcc else 0)-0x100c)
    code += bytes.fromhex('48 63 04 8a' if gcc else '8b 84 8a 28 10 00 00')
    code += bytes.fromhex('48 01 c2 ff e2' if into_base else '48 01 d0 ff e0')
    buf[0x1000:0x1000+len(code)] = code
    buf[0x101c:0x101f] = b'\xc3'*3
    delta = 0x1028 if gcc else 0
    pack_into('<ii', buf, 0x1028, 0x101d-delta, 0x101e-delta)
    d = Discovery(PE(buf))
    f = d.functions[BASE+0x1000]
    assert d.tables == set(range(BASE+0x1028, BASE+0x1030))
    assert not d.tables.intersection(f.code)
    assert not any(d.callback(a) for a in d.tables)
    assert list(f.switches.values()) == [[BASE+0x101d, BASE+0x101e]]
    assert 'switch(' in translate(f)


@pytest.mark.parametrize('copy', ['4889cb', '0f59c1', '4885c9'])
def test_gcc_range_guard_scheduling(copy):
    buf = fixture()
    # MOV and MULPS preserve CMP flags. TEST replaces them.
    code = bytes.fromhex('83f901 '+copy+' 7714 488d15')+pack('<i', 0x1028-0x100f)
    code += bytes.fromhex('4863048a 4801c2 ffe2')
    buf[0x1000:0x1000+len(code)] = code
    buf[0x101c:0x101f] = b'\xc3'*3
    pack_into('<ii', buf, 0x1028, -11, -10)
    f = Discovery(PE(buf)).functions[BASE+0x1000]
    assert list(f.switches.values()) == ([] if copy=='4885c9' else [[BASE+0x101d, BASE+0x101e]])


@pytest.mark.parametrize('ambiguous', [False, True])
def test_hoisted_gcc_table(ambiguous):
    buf=fixture()
    # Two LEAs into RDX, then a separate block consumes the table base.
    code=bytes.fromhex('488d15')+pack('<i',0x2500-0x1007)
    code+=bytes.fromhex('488d15')+pack('<i',0x2600-0x100e)
    code+=bytes.fromhex('eb00 83f901 7709 4863048a 4801d0 ffe0 c3c3c3')
    buf[0x1000:0x1000+len(code)]=code
    pack_into('<ii',buf,0x2600,0x101f-0x2600,0x1020-0x2600)
    if ambiguous:
        pack_into('<ii',buf,0x2500,0x101f-0x2500,0x1020-0x2500)
    f=Discovery(PE(buf)).functions[BASE+0x1000]
    assert list(f.switches.values())==([] if ambiguous else [[BASE+0x101f,BASE+0x1020]])


def test_empty_mingw_lists_need_both_references():
    buf=fixture()
    pack_into('<qqqq',buf,0x1fe0,-1,0,-1,0)
    pack_into('<QQ',buf,0x2080,BASE+0x1fe0,BASE+0x1ff8)
    pack_into('<IIHH',buf,0x2060,0x2000,12,0xa080,0xa088)
    d=Discovery(PE(buf))
    assert not ({BASE+0x1fe0,BASE+0x1ff8} & d.functions.keys())
    pack_into('<H',buf,0x206a,0)
    assert Discovery(PE(buf)).functions[BASE+0x1fe0].error=='invalid-encoding'
    pack_into('<H',buf,0x206a,0xa088)
    pack_into('<i',buf,0x1001,0x1fe0-0x1005)
    assert Discovery(PE(buf)).functions[BASE+0x1fe0].evidence=='call'


def test_mingw_ctor_pair_is_data_only_for_reloc_evidence():
    buf = fixture()
    # A pointer into a complete pair of GNU constructor/destructor lists.
    pack_into('<II',buf,OPT+112+8*5,0x2060,24)
    pack_into('<Q',buf,0x2080,BASE+0x1fd0)
    pack_into('<IIHH',buf,0x206c,0x1000,12,0xafd8,0)
    pack_into('<qQQqQ',buf,0x1fd0,-1,BASE+0x1100,0,-1,0)
    d=Discovery(PE(buf))
    assert BASE+0x1fd0 not in d.functions
    assert d.functions[BASE+0x1100].evidence=='dir64'
    # A direct call beats the data heuristic, even when the bytes are invalid.
    pack_into('<i',buf,0x1001,0x1fd0-0x1005)
    root=Discovery(PE(buf)).functions[BASE+0x1fd0]
    assert root.evidence=='call' and root.error=='invalid-encoding'


@pytest.mark.parametrize('spill', ['488909','488b19','488b11','89c3 31db','89c3 31d2'])
def test_scheduled_switch(spill):
    buf=fixture()
    # As below, with an XMM load after the LEA and a spill or restore
    # between ADD and JMP. Restoring RDX clobbers the destination.
    code=bytes.fromhex('83f901 7721 488d15')+pack('<i',-0x100c)
    code+=bytes.fromhex('8b948a 28100000 488d05')+pack('<i',-0x101a)
    if len(spill)==6:
        code+=bytes.fromhex('660f6f01')
    code+=bytes.fromhex('4801c2 '+spill+' ffe2')
    buf[0x1000:0x1000+len(code)]=code
    buf[0x1026:0x1028]=bytes.fromhex('c3c3')
    pack_into('<II',buf,0x1028,0x1026,0x1027)
    f=Discovery(PE(buf)).functions[BASE+0x1000]
    expected=[] if spill in ('488b11','89c3 31d2') else [[BASE+0x1026,BASE+0x1027]]
    assert list(f.switches.values())==expected


def test_switch_reloading_image_base():
    buf=fixture()
    # cmp ecx,1 / ja default / lea rdx,image / mov edx,[rdx+rcx*4+table]
    # lea rax,image / add rdx,rax / jmp rdx
    code=bytes.fromhex('83f901 771d 488d15')+pack('<i',-0x100c)
    code+=bytes.fromhex('8b948a 28100000 488d05')+pack('<i',-0x101a)
    code+=bytes.fromhex('4801c2 ffe2')
    buf[0x1000:0x1000+len(code)]=code
    buf[0x1022:0x1025]=bytes.fromhex('c3c3c3')
    pack_into('<II',buf,0x1028,0x1023,0x1024)
    d=Discovery(PE(buf))
    assert list(d.functions[BASE+0x1000].switches.values())==[[BASE+0x1023,BASE+0x1024]]



@pytest.mark.parametrize('remap', [False, True])
def test_inline_byte_switch_with_hoisted_guard(remap):
    raw=fixture()
    code=bytes.fromhex('488d15')+pack('<i',-0x1007)
    code+=bytes.fromhex('0fb68402 28100000' if remap else '0fb6c0')
    code+=bytes.fromhex('8b8c82 20100000 4801d1 ffe1')
    raw[0x1000:0x1000+len(code)]=code
    raw[0x101e:0x1020]=b'\xc3\xc3'
    pack_into('<II',raw,0x1020,0x101e,0x101f)
    raw[0x1028:0x102c]=bytes((0,1,1,0))
    d=Discovery(PE(raw))
    assert not d.unrecovered and d.tables==set(range(BASE+0x1020,BASE+0x1028))
    assert list(d.functions[BASE+0x1000].switches.values())==[[BASE+0x101e,BASE+0x101f]]


@pytest.mark.parametrize('branch,count', [('76',9),('74',None)])
def test_rounded_block_copy_bound(branch,count):
    from iced_x86 import Decoder
    from winx64.switches import computed_bound
    # The early JBE and loop exit both reach the rounding LEA. A JE after a
    # TEST on another value cannot supply that unsigned length guarantee.
    code=bytes.fromhex('4981f800010000 '+branch+' 10 4981e800010000 4981f800010000 73f0 '
                       '4d8d481f 4983e1e0 4d89cb 49c1eb05 478b9c9a 00260000')
    *trail,load=Decoder(64,code,ip=BASE)
    assert computed_bound(trail,load)==count

def relative_table(prefix, tail, count, *, inline=False):
    raw = fixture()
    table = 0x1030-4*count if inline else 0x2500
    code = bytes.fromhex(prefix+' 488d05')
    code += pack('<i',table-0x1000-len(code)-4)+bytes.fromhex(tail)
    assert len(code)<=0x20
    raw[0x1000:0x1000+len(code)] = code
    raw[0x1020:0x1028] = b'\xc3'*8
    pack_into('<'+'i'*count,raw,table,*(0x1020+j-table for j in range(count)))
    return Discovery(PE(raw))


@pytest.mark.parametrize('spill,valid', [
    ('', True), ('894c2414', True), ('88442411', False), ('4883c408', False),
])
def test_spilled_mask_dispatch(spill,valid):
    d = relative_table('83e107 894c2410 '+spill+' 8b542410','48631490 4801d0 ffe0',8)
    assert bool(d.unrecovered)!=valid
    assert d.switch_targets == (set(range(BASE+0x1020,BASE+0x1028)) if valid else set())


@pytest.mark.parametrize('prefix,valid', [
    ('8d48d8 83f903 7718',True), ('83f903 771b',False), ('8d48d8 83f903 7718 ffc1',False)
])
def test_copied_relative_base(prefix,valid):
    d = relative_table(prefix,'4889c2 48630488 4801d0 ffe0',4)
    assert bool(d.unrecovered)!=valid


@pytest.mark.parametrize('width,valid', [(2,True),(3,False)])
def test_guard_requires_exact_adjacent_extent(width,valid):
    d = relative_table('807d2001 771a','48631490 4801d0 ffe0',width,inline=True)
    assert bool(d.unrecovered)!=valid


def test_shifted_guarded_copy():
    d = relative_table('89ca c1ea04 83f97f 7717 89d1','48631488 4801d0 ffe0',8)
    assert not d.unrecovered and len(d.switch_targets)==8


@pytest.mark.parametrize('arm,valid', [('4883fa03',True),('4883f903',False)])
def test_backward_guard_requires_every_arm(arm,valid):
    from winx64.signed_dispatch import signed_dispatch
    from winx64.discover import Function
    from iced_x86 import Decoder
    raw = fixture()
    pack_into('<4i',raw,0x2500,*(0x1020+j-0x2500 for j in range(4)))
    code = bytes.fromhex('85ff 7516 4883fa03 7716 488d05 ef140000 48631490 4801d0 ffe0 '+arm+' 76ea')
    start = BASE+0x1000
    f = Function(start,'test',{i.ip:i for i in Decoder(64,code,ip=start)})
    pe = PE(raw)
    result = signed_dispatch(pe,f,f.code[start+24],Discovery(pe).owner)
    assert bool(result)==valid
    if valid:
        assert result[0]==set(range(start+32,start+36))
