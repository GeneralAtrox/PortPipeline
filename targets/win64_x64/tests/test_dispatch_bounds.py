"""Re-encoded dispatch paths. No commercial images needed for replay."""
from struct import pack, pack_into

import pytest

from test_pe64 import BASE
from test_win64_ecosystem_hardening import directory, dispatch
from winx64.discover import Discovery
from winx64.pe import PE
from x64.lift import translate


def replay(code, values, table=0x2600, signed=False, end=0x1100, extra=b''):
    raw = directory((0x1000, end, 0x2020))
    raw[0x1000:0x1100] = b'\xc3'*256
    raw[0x1000:0x1000+len(code)] = code
    for j, target in enumerate(values):
        pack_into('<i', raw, table+4*j, target-(table if signed else 0))
    after = table+4*len(values)
    raw[after:after+len(extra)] = extra
    d = Discovery(PE(raw))
    f = d.functions[BASE+0x1000]
    if f.switches:
        assert 'default: abort()' in translate(f, threaded=True)
    return [[t-BASE for t in ts] for ts in f.switches.values()], {t-BASE for t in d.tables}


def lea(prefix, opcode, rva):
    return prefix+bytes.fromhex(opcode)+pack('<i',rva-0x1007-len(prefix))


@pytest.mark.parametrize('bit', ['31d2 39d9 0f9cc2', '48c1ea3f'])
def test_boolean_scaled_pair(bit):
    # RDX holds a SETcc or sign bit. RAX contributes the other bit.
    d = dispatch('31c0 39d9 0f9fc0 '+bit+' 8d0442')
    assert d.tables == set(range(BASE+0x2600,BASE+0x2610))
    assert list(d.functions[BASE+0x1000].switches.values()) == [
        list(range(BASE+0x1070,BASE+0x1074))]


@pytest.mark.parametrize('bit', [
    '0f9cc2', '31d2 0f9cc6', '31d2 0f9cc2 ffc2', '48c1ea3e', '7402 31d2 0f9cc2',
])
def test_partial_register_or_bypass_does_not_prove_bit(bit):
    d = dispatch('31c0 39d9 0f9fc0 '+bit+' 8d0442')
    assert not d.tables


@pytest.mark.parametrize('last', [0x1060,0x1100,0x10f0])
def test_signed_enum_complete_unwind_suffix(last):
    code = lea(bytes.fromhex('8b02'),'488d0d',0x10f0)
    code += bytes.fromhex('48630481 4801c8 ffe0')
    result, data = replay(code,[0x1040,0x1050,0x1040,last],0x10f0,True)
    if last==0x1060:
        assert result==[[0x1040,0x1050,0x1060]] and data==set(range(0x10f0,0x1100))
    else:
        assert not result and not data


@pytest.mark.parametrize('bound', [3,5])
def test_copied_guard_tightens_byte_map(bound):
    code = lea(b'','488d35',0)
    code += bytes.fromhex('89d0 83fa07 7740 83f8')+bytes([bound])
    code += bytes.fromhex('773b 0fb68416 0c260000 8b8c86 00260000 4801f1 ffe1')
    # The old guard included the non-map 0xff bytes.
    result,data = replay(code,[0x1060,0x1070,0x1080],extra=bytes([0,1,2,1,0,1,255,255]))
    assert result==[[0x1060,0x1070,0x1080]]
    assert data==set(range(0x2600,0x260c+bound+1))


@pytest.mark.parametrize('branch,count', [('72',3),('76',4)])
def test_taken_edge_into_image_base_add(branch,count):
    code = bytes.fromhex('4983f803 '+branch+'01 c3')
    code = lea(code,'4c8d0d',0)
    code += bytes.fromhex('438b8481 00260000 4901c1 4c01c1 4c89d8 41ffe1')
    result,data = replay(code,range(0x1060,0x1065))
    assert result==[list(range(0x1060,0x1060+count))]
    assert data==set(range(0x2600,0x2600+count*4))


@pytest.mark.parametrize('clobber', ['', 'ffc0'])
def test_split_cdqe_dispatch(clobber):
    code = bytes.fromhex('83f803 775b 4898 85d2 7401 c3 '+clobber)
    code = lea(code,'488d15',0)+bytes.fromhex('8b8c82 00260000 4801d1 ffe1')
    result,data = replay(code,range(0x1060,0x1065))
    if clobber:
        assert not result and not data
    else:
        assert result==[list(range(0x1060,0x1064))]


@pytest.mark.parametrize('change', ['', '31db', 'b701'])
def test_conditional_constants_across_call(change):
    code = bytes.fromhex('bb07000000 b802000000 85c9 0f44d8 ffd1 '+change)
    code = lea(code,'488d15',0)+bytes.fromhex('4863c3 8b8c82 00260000 4801d1 31d2 ffe1')
    result,data = replay(code,range(0x1060,0x1069))
    if change:
        assert not result and not data
    else:
        assert result==[[0x1062,0x1067]]


@pytest.mark.parametrize('mid', ['0f293424','31c9'])
def test_scheduled_base_pair(mid):
    code = lea(bytes.fromhex('83ff03 775b'),'488d0d',0)+bytes.fromhex(mid)
    code = lea(code,'488d05',0)+bytes.fromhex('8b8cb9 00260000 4801c1 ffe1')
    result,_ = replay(code,range(0x1060,0x1065))
    assert result==([list(range(0x1060,0x1064))] if mid=='0f293424' else [])


@pytest.mark.parametrize('store', ['f30f114104','f30f114108'])
def test_scheduled_simd_store_between_slot_compare_and_branch(store):
    code = bytes.fromhex('83790803 '+store+' 7755 8b5108')
    code = lea(code,'488d05',0x2600)+bytes.fromhex('48631490 4801d0 ffe0')
    result,_ = replay(code,range(0x1060,0x1065),signed=True)
    assert result==([list(range(0x1060,0x1064))] if store.endswith('04') else [])


@pytest.mark.parametrize('other', [0x1080,0x1081])
def test_explicit_guard_default_at_row_end(other):
    code = lea(bytes.fromhex('80f903 777b'),'4c8d05',0x2600)
    code += bytes.fromhex('0fb6c9 49630488 4901c0 41ffe0')
    result,_ = replay(code,[0x1060,other,0x1061,other],signed=True,end=0x1080)
    assert result==([[0x1060,0x1061,0x1080]] if other==0x1080 else [])


@pytest.mark.parametrize('rhs,expected', [
    ('31d2 39f7 0f93c2 01d2', [0x1060,0x1061,0x1062,0x1063]),
    ('31d2 39f7 0f93c2 01da', []),  # unknown addend
    ('31d2 39f7 0f93c6 01d2', []),  # high-byte alias
    ('31d2 39f7 0f93c2 ffd3', []),  # volatile clobber
])
def test_joined_case_sign_and_doubled_bit(rhs, expected):
    # The direct path carries zero. The fallthrough doubles a condition.
    other = bytes.fromhex(rhs)
    code = bytes.fromhex('31d2 85c9 74')+bytes([len(other)])+other
    code += bytes.fromhex('89f8 c1e81f 09d0')
    code = lea(code,'488d0d',0x2600)+bytes.fromhex('48630481 4801c8 ffe0')
    result,_ = replay(code,range(0x1060,0x1065),signed=True)
    assert result==([expected] if expected else [])


def test_zero_sign_and_zero_flag_is_single_entry():
    code = lea(bytes.fromhex('31d2 31c0 c1e81f 09d0'),'488d0d',0x2600)
    result,data = replay(code+bytes.fromhex('48630481 4801c8 ffe0'),range(0x1060,0x1065),signed=True)
    assert result==[[0x1060]] and data==set(range(0x2600,0x2604))


def test_constant_choice_preserves_complete_inline_table():
    code = bytes.fromhex('bb07000000 b802000000 85c9 0f44d8 ffd1')
    code = lea(code,'488d15',0)+bytes.fromhex('4863c3 8b8c82 e0100000 4801d1 ffe1')
    result,data = replay(code,range(0x1060,0x1068),table=0x10e0)
    assert result==[list(range(0x1060,0x1068))]
    assert data==set(range(0x10e0,0x1100))
