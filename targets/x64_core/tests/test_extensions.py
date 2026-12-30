"""Cross-check modern integer and vector operations without executable PE inputs."""
from pathlib import Path
from types import SimpleNamespace
import sys
import pytest

CORE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CORE), str(CORE/'translator'), str(CORE.parent/'win64_x64')]
import validate as gate
from winx64.discover import Function
from x64.decode import decode, name
from fused64 import fused, convert
from step64 import boundary, cpuid
from unicorn64 import Interpreter, vector

BASE = 0x140020000
CASES = {
    'movddup':'f20f12c1', 'shrd':'480facc903', 'shld':'480fa4c91f',
    'pmovsxdq':'660f3825c1', 'pmovzxbd':'660f3831c1', 'pmulld':'660f3840c1',
    'pshufb':'660f3800c1', 'pcmpgtq':'660f3837c1', 'popcnt':'f3480fb8c2',
    'tzcnt':'f3480fbcc2', 'lzcnt':'f3480fbdc2', 'shlx':'c4e2f1f7c2',
    'shrx':'c4e2f3f7c2', 'sarx':'c4e2f2f7c2', 'andn':'c4e2f0f2c2',
    'bextr':'c4e2f0f7c2', 'bzhi':'c4e2f0f5c2', 'pext':'c4e2f2f5c2',
    'pdep':'c4e2f3f5c2', 'mulx':'c4e2f3f6c2', 'blsi':'c4e2f8f3da',
    'blsr':'c4e2f8f3ca', 'blsmsk':'c4e2f8f3d2', 'cpuid':'0fa2', 'int':'cd29',
    'xgetbv':'0f01d0', 'vcvtps2ph':'c4e37d1dc100', 'vcvtph2ps':'c4e27d13c1',
    'vfmadd132ps':'c4e27598c2', 'vfmadd213ss':'c4e271a9c2', 'vfmadd231sd':'c4e2f1b9c2',
    'vpmulld':'c4e27540c2', 'vxorps':'c5f057c2', 'vzeroupper':'c5f877',
    'vpaddd':'c5f5fec2', 'rcr':'48d1d8', 'rcl':'48d1d0'
}


def test_fused_cancellation_and_rounding():
    # (1+2^-23)*(1-2^-23)-1. Separately rounded operations produce zero.
    assert fused(0x3f800001,0x3f7ffffe,0xbf800000,32) == 0xa8800000
    assert fused(0x3ff0000000000001,0x3feffffffffffffe,0xbff0000000000000,64) == 0xb970000000000000
    assert fused(0,0x7f800000,0,32) == 0xffc00000
    assert convert(0x3f801000,32,16) == 0x3c00
    assert convert(0x3f801000,32,16,2) == 0x3c01
    assert convert(1,16,32) == 0x33800000


def test_features():
    assert cpuid(7,0)[1] == (1<<3)|(1<<5)|(1<<8)
    assert not any(cpuid(7,1))
    assert cpuid(1,0)[2] & (1<<28)
    assert cpuid(13,0)[0] == 7


def test_nds_alias_unicorn():
    raw = bytes.fromhex('c5fa59c8c3')
    vm = Interpreter({BASE:raw},{})
    v = vector(BASE,0,{})
    v.xmm[:2] = [0x40000000,0x40400000]
    code = {BASE+j:decode(raw,j,BASE+j) for j in (0,4)}
    assert vm.run(v,code).xmm[1] == 0x40800000


@pytest.mark.skipif(not gate.VS.exists(),reason='Windows toolchains')
def test_extensions_compiled(tmp_path):
    group = []
    with (tmp_path/'vectors.bin').open('wb') as stream:
        for index,(mnemonic,raw) in enumerate(CASES.items()):
            pc = BASE+index*4096
            image = SimpleNamespace(base=pc,buf=bytes.fromhex(raw),executable=lambda x: False)
            i = decode(image.buf,ip=pc)
            assert name(i) == mnemonic
            f = Function(pc,'test',{pc:i})
            group.append(f)
            def setup(v, pe, seed):
                if mnemonic in ('cpuid','xgetbv'):
                    return
                v.regs[1] = (0,1,8,63,64,65,0x3f04,0xffff)[seed]
                v.regs[2] = (0,1,8,2**63,2**64-1,255,0x80000101,0xabcdef)[seed]
                if not mnemonic.startswith('v'):
                    v.xmm[0] |= 0xdeadbeef << 160
                if mnemonic == 'vfmadd213ss' and seed == 0:
                    v.xmm[:3] = [0x3f800001,0x3f7ffffe,0xbf800000]
            for seed in range(8):
                initial,expected,_ = boundary(f,image,seed,True,setup)
                gate.record(stream,index,gate.mask(f),initial,expected)
    gate.run_judge(tmp_path,group,8*len(group))
