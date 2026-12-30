"""Enumerate long-mode register and memory forms advertised by the virtual CPU."""
from pathlib import Path
import sys
import pytest
from iced_x86 import (Code, CpuidFeature, Instruction, Register, OpCodeOperandKind,
                      OpKind, Encoder, Decoder)

CORE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CORE), str(CORE/'translator'), str(CORE.parent/'win64_x64')]
import validate as gate
from x64.lift import operation

FEATURES = {getattr(CpuidFeature,k) for k in (
    'SSE3 SSSE3 SSE4_1 SSE4_2 AVX AVX2 BMI1 BMI2 F16C FMA LZCNT POPCNT').split()}
TYPES = {v:k for k,v in vars(OpCodeOperandKind).items() if k.isupper()}
REGS = {'XMM':Register.XMM0, 'YMM':Register.YMM0, 'MM':Register.MM0, 'R8':Register.AL,
        'R16':Register.AX, 'R32':Register.EAX, 'R64':Register.RAX}


def encode(code, memory):
    inst = Instruction()
    inst.code = code
    for j, k in enumerate(inst.op_code().op_kinds()):
        t = TYPES[k]
        if t == 'IMM8':
            inst.set_op_kind(j,OpKind.IMMEDIATE8)
            inst.immediate8 = 3
        elif t == 'SEG_RDI':
            inst.set_op_kind(j,OpKind.MEMORY_SEG_RDI)
        elif t.startswith('MEM') or memory and t.endswith('_OR_MEM'):
            inst.set_op_kind(j,OpKind.MEMORY)
            inst.memory_base = Register.RSI
            if t.startswith('MEM_VSIB'):
                inst.memory_index = Register.YMM5 if t.endswith('Y') else Register.XMM5
        else:
            inst.set_op_register(j,REGS[t.split('_')[0]]+j)
    encoder = Encoder(64)
    encoder.encode(inst,0x1000)
    return encoder.take_buffer()


def matrix():
    for key,code in vars(Code).items():
        if not key.isupper():
            continue
        i = Instruction()
        i.code = code
        features = set(i.cpuid_features())
        if not i.op_code().mode64 or not features:
            continue
        if features <= FEATURES or key.startswith('FISTTP_'):
            yield encode(code,False)
            yield encode(code,True)


@pytest.mark.skipif(not gate.VS.exists(),reason='Windows toolchains')
def test_strict_matrix(tmp_path):
    forms = sorted(set(matrix()))
    assert len(forms) == 1502
    source = tmp_path/'forms.c'
    rows = ['#include "x64_cpu.h"',
            'void xb_x87_stop(XbCpu*c,const char*s){(void)c;(void)s;abort();}']
    for j,raw in enumerate(forms):
        i = Decoder(64,raw,ip=0x1000).decode()
        rows.append(f'void form{j}(X64Cpu*c){{ {operation(i)} }} /*{i}*/')
    rows.append('int main(void){return 0;}')
    source.write_text('\n'.join(rows))
    for compiler in gate.COMPILERS:
        gate.compile_c(tmp_path,compiler,[source,*(gate.SHARED/f'xb_x87{x}.c' for x in ('','_conv','_num'))])
