"""Exercise the emitted operations with independent synthetic expectations."""
import math
from pathlib import Path
import subprocess
import sys

CORE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(CORE.parent/'win64_x64'))
import validate as gate
from x64.decode import decode
from x64.lift import operation


def op(raw):
    return operation(decode(bytes.fromhex(raw), 0, 0x1000))


def test_virtual(tmp_path):
    lines = ['''#include "x64_cpu.h"
#include <math.h>
#include <assert.h>
void xb_x87_stop(XbCpu*c,const char*s){(void)c;(void)s;abort();}
u32 rd16(u32 a){(void)a;abort();}
u32 rd32(u32 a){(void)a;abort();}
void wr16(u32 a,u32 v){(void)a;(void)v;abort();}
void wr32(u32 a,u32 v){(void)a;(void)v;abort();}
static void push(X64Cpu*c,double x){u64 b; memcpy(&b,&x,8); xb_fld64(&c->fp,b);}
static double pop(X64Cpu*c){
    double x; u64 b=xb_fst64(&c->fp); xb_fpop(&c->fp); memcpy(&x,&b,8); return x;
}
int main(void){X64Cpu state,*c=&state; x64_init(c);''']
    for x, y in [(0.25, 2.), (0.375, -3.), (-0.125, 1.)]:
        cases = {0xf0:[2**x-1,y], 0xf2:[1., math.tan(x),y], 0xf3:[math.atan2(y,x)],
                 0xf4:[math.frexp(x)[0]*2, float(math.frexp(x)[1]-1),y],
                 0xf5:[math.remainder(x,y),y], 0xf8:[math.fmod(x,y),y],
                 0xf9:[y*math.log2(1+x)], 0xfb:[math.cos(x),math.sin(x),y],
                 0xfd:[math.ldexp(x,int(y)),y], 0xfe:[math.sin(x),y], 0xff:[math.cos(x),y]}
        if x > 0:
            cases[0xf1] = [y*math.log2(x)]
        for k, expected in cases.items():
            lines.append(f'push(c,{y}); push(c,{x}); '+op(f'd9{k:x}'))
            for value in expected:
                lines.append(f'assert(fabs(pop(c)-({value}))<1e-14);')
            lines.append('assert(c->fp.fempty==255);')
    lines += ['c->tsc=0xffffffffull;',op('0f31'),'assert(c->rdx==1 && c->rax==99);',
              op('0f31'),'assert(c->rax==199);','c->rax=123;',op('f3480f1ec8'),
              op('f30faef0'),'assert(c->rax==123);']
    for raw in ['f20faef1','660faef1']:
        lines += ['c->flags=STATUS|1024;', op(raw), 'assert(c->flags==1024);']
    rng = 0
    for raw, bits in [('480fc7f0',64),('660fc7f0',16),('0fc7f0',32)]:
        rng = (6364136223846793005*rng+1442695040888963407) % 2**64
        expected = (rng % 2**bits) | (0xffffffffffff0000 if bits == 16 else 0)
        lines += ['c->flags=STATUS|1024; c->rax=~0ull;',op(raw),
                  f'assert(c->rax=={expected}ull && c->flags==1025);']
    lines.append('return 0;}')
    src = tmp_path/'virtual.c'
    src.write_text('\n'.join(lines))
    for compiler in gate.COMPILERS:
        gate.compile_c(tmp_path,compiler,[src,*(gate.SHARED/f'xb_x87{x}.c'
                        for x in ('','_conv','_num','_trans'))])
        subprocess.run([tmp_path/'judge.exe'], check=True, cwd=tmp_path)
