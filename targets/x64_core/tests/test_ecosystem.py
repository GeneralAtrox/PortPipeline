"""Synthetic state transitions beyond the ordinary GPR/XMM slice judge."""
from pathlib import Path
import subprocess
import sys

CORE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(CORE.parent/'win64_x64'))
import validate as gate
from x64.decode import decode
from x64.lift import operation
from unicorn64 import Interpreter, vector
from winx64.discover import Function


def test_stack_flags_unicorn(tmp_path):
    group = []
    with (tmp_path/'vectors.bin').open('wb') as stream:
        for j, raw in enumerate(('9c 58', '51 9d 9c 58', '9c 31c0 9d')):
            ip = 0x140001000 + j*4096
            buf = bytes.fromhex(raw+' c3')
            f = Function(ip, 'test')
            pc = ip
            while pc < ip+len(buf):
                i = decode(buf, pc-ip, pc)
                f.code[pc] = i
                pc = i.next_ip
            group.append(f)
            vm = Interpreter({ip: buf}, {})
            for seed in range(16):
                initial = vector(ip, seed, {})
                initial.regs[17] |= (seed*0x805) & 0xcd5
                initial.regs[1] = 0x202 | ((seed*0xa9) & 0xcd5)
                gate.record(stream, j, 0xcd5, initial, vm.run(initial))
    gate.run_judge(tmp_path, group, 48)


def emit(raw):
    return '{ '+operation(decode(bytes.fromhex(raw), ip=0x1000))+' }'


PRELUDE = r'''
#include "x64_cpu.h"
#include <stdio.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"line %d\n",__LINE__); exit(2); } } while(0)
static u8 data[1024];
static u8 *mapped(X64Cpu *c,u64 a,u32 n,int writing) {
    (void)c; (void)writing;
    CHECK(a>=0x100000000ull && a-0x100000000ull<=sizeof(data)-n);
    return data+(a-0x100000000ull);
}
void xb_x87_stop(XbCpu *c,const char *s){(void)c;(void)s;exit(3);}
u32 rd16(u32 a){(void)a;abort();}
u32 rd32(u32 a){(void)a;abort();}
void wr16(u32 a,u32 v){(void)a;(void)v;abort();}
void wr32(u32 a,u32 v){(void)a;(void)v;abort();}
'''


def adx():
    # Full-precision Python addition supplies both the result and carry-out.
    for prefix, bit in [('66', 1), ('f3', 2048)]:
        for w, rex in [(32, ''), (64, '48')]:
            mask = (1 << w)-1
            for arg, modrm in [('c->rcx', 'c1'), ('memory', '01')]:
                for a, b in [(mask, 0), (mask, mask), (0, mask), (42, 9), (1 << (w-1), 1 << (w-1))]:
                    for carry in [0, 1]:
                        flags = (0xeda & ~bit) | (carry*bit)
                        total = a+b+carry
                        out = (flags & ~bit) | ((total >> w)*bit)
                        yield f'c->rax={a | (2**64-1-mask)}ull; c->flags={flags}; c->rcx=0x100000000ull;'
                        yield (f'xwrite(c,c->rcx,8,{b}ull);' if arg == 'memory' else f'c->rcx={b}ull;')
                        yield emit(prefix+rex+'0f38f6'+modrm)
                        yield f'CHECK(c->rax=={total & mask}ull && c->flags=={out});'


def packed():
    for raw, result in [
        ('0fd5c1', 0xfffe00008000fffe), ('0fe5c1', 0xffff0000ffff0000),
        ('0ffdc1', 0x0001000280018001), ('0ff9c1', 0xfffdfffe7fff7ffd),
        ('0fedc1', 0x0001000280017fff), ('0fefc1', 0xfffd000280017ffd),
        ('0f60c1', 0x00800100007f02ff), ('0f68c1', 0x00ff02ff00000200),
        ('0f61c1', 0x0001800000027fff), ('0f69c1', 0x0002ffff00020000),
        ('0f62c1', 0x0001000280007fff), ('0f6ac1', 0x00020002ffff0000),
        ('0f67c1', 0x02020102000000ff), ('0f71e003', 0xffff0000f0000fff),
        ('0f73d008', 0x00ffff000080007f),
        ('f20fd6c1', 0x123456789abcdef0), ('0ffec1', 0x0001000280018001),
        ('0f72e008', 0xffffff00ff80007f), ('0fe2c1', 0xffffffffffffffff),
        ('0ff6c1', 1019), ('0f70c11b', 0x0002000100020002),
    ]:
        yield 'c->fp.ftop=5; c->fp.fempty=255; c->fp.st[0].se=0;'
        yield 'c->ymm[1].q[0]=0x123456789abcdef0ull; c->ymm[1].q[1]=~0ull;'
        yield 'c->fp.st[0].sig=0xffff000080007fffull; c->fp.st[1].sig=0x0002000200010002ull;'
        yield emit(raw)
        yield f'CHECK(c->fp.st[0].sig==0x{result:x}ull && c->fp.st[0].se==65535);'
        yield 'CHECK(!c->fp.ftop && !c->fp.fempty && c->fp.st[1].sig==0x0002000200010002ull);'
    yield 'c->fp.ftop=3; c->fp.fempty=255; c->fp.st[1].se=123; c->rax=~0ull;'
    yield emit('0fc5c1fd')  # PEXTRW EAX,MM1,253 selects word 1
    yield 'CHECK(!c->fp.ftop && !c->fp.fempty && c->rax==1 && c->fp.st[1].se==123);'


def state_cases():
    yield 'c->flags=0x1b0202; c->rsp=0x100000200ull;'
    yield emit('9c')
    yield 'CHECK(xread(c,c->rsp,8)==0x180202); xwrite(c,c->rsp,8,~0ull);'
    yield emit('9d')
    yield 'CHECK(c->rsp==0x100000200ull && c->flags==0x3c4fd7);'
    yield 'c->tsc=0xffffffffull; c->rcx=15;'
    yield emit('0f01f9')
    yield 'CHECK(c->tsc==0x100000063ull && c->rdx==1 && c->rax==99 && c->rcx==0);'
    rng = 0
    for raw, width in [('660fc7f8', 16), ('0fc7f8', 32), ('480fc7f8', 64)]:
        rng = (rng*6364136223846793005+1442695040888963407) % 2**64
        value = (rng % 2**width) | (0xffffffffffff0000 if width == 16 else 0)
        yield 'c->flags=STATUS|1026; c->rax=~0ull;'
        yield emit(raw)
        yield f'CHECK(c->flags==1027 && c->rax=={value}ull);'
    yield 'c->rcx=0x100000000ull; c->fp.ftop=5; xwrite(c,c->rcx,8,0x123456789abcdef0ull);'
    yield emit('0f6f09')  # mm1 <- [rcx]
    yield 'CHECK(!c->fp.ftop && !c->fp.fempty && c->fp.st[1].se==65535);'
    yield 'CHECK(c->fp.st[1].sig==0x123456789abcdef0ull && !c->fp.st[6].sig);'
    yield emit('0f6fd1')  # mm2 <- mm1
    yield emit('0f7ed0')  # eax <- mm2
    yield 'CHECK(c->rax==0x9abcdef0);'
    yield emit('0f6ed8')  # mm3 <- eax
    yield 'CHECK(c->fp.st[3].sig==0x9abcdef0 && c->fp.st[3].se==65535);'
    yield emit('0f7f51 08')
    yield 'CHECK(xread(c,c->rcx+8,8)==0x123456789abcdef0ull);'
    yield emit('0f6e21')  # mm4 <- dword [rcx]
    yield emit('0f7e61 08')  # dword [rcx+8] <- mm4
    yield 'CHECK(c->fp.st[4].sig==0x9abcdef0 && xread(c,c->rcx+8,8)==0x123456789abcdef0ull);'
    yield from packed()
    yield emit('0f77')
    yield 'CHECK(c->fp.fempty==255 && c->fp.st[1].sig==0x0002000200010002ull);'
    for raw in ['dae9', 'ded9']:
        for lhs, rhs, cc in [(1, 2, 0x100), (2, 2, 0x4000), (3, 2, 0)]:
            yield f'xb_fild(&c->fp,{rhs}); xb_fild(&c->fp,{lhs});'
            yield emit(raw)
            yield f'CHECK(c->fp.fsw=={cc} && !c->fp.ftop && c->fp.fempty==255);'
        yield 'xb_fild(&c->fp,0); xb_fld80(&c->fp,0xc000000000000000ull,0x7fff);'
        yield emit(raw)
        yield f'CHECK(c->fp.fsw=={0x4500 + (raw=="ded9")} && c->fp.fempty==255);'
        yield 'xb_fninit(&c->fp);'
    for raw, wide in [('', False), ('48', True)]:
        yield '''
        memset(data,0xa5,sizeof data);
        c->fip=0x123456789ull; c->fdp=0x23456789aull; c->fop=0x456;
        c->fp.mxcsr=0x5f80; c->fp.fcw=0x27f;
        xb_fild(&c->fp,1); xb_fild(&c->fp,-2);
        c->ymm[15].q[1]=0x1234; c->ymm[0].q[0]=0x9876;
        '''
        yield emit(raw+'0fae01')
        yield '''
        CHECK(xread(c,c->rcx,2)==0x27f && xread(c,c->rcx+2,2)==0x3000 && data[4]==0xc0);
        CHECK(xread(c,c->rcx+32,8)==0x8000000000000000ull && xread(c,c->rcx+40,2)==0xc000);
        CHECK(xread(c,c->rcx+56,2)==0x3fff && xread(c,c->rcx+24,4)==0x5f80);
        CHECK(xread(c,c->rcx+408,8)==0x1234 && data[464]==0xa5 && data[511]==0xa5);
        memset(&c->fp,0,sizeof c->fp); memset(c->ymm,0,sizeof c->ymm);
        c->ymm[15].q[2]=0xf00; c->fip=c->fdp=c->fop=0;
        '''
        yield emit(raw+'0fae09')
        yield f'CHECK(c->fip=={0x123456789 if wide else 0x23456789}ull && c->fop==0x456);'
        yield f'CHECK(c->fdp=={0x23456789a if wide else 0x3456789a}ull);'
        yield '''
        CHECK(c->fp.fempty==63 && c->fp.ftop==6 && c->fp.st[6].se==0xc000);
        CHECK(c->fp.mxcsr==0x5f80 && c->fp.fcw==0x27f && !c->fp.fsw);
        CHECK(c->ymm[15].q[2]==0xf00 && c->ymm[15].q[1]==0x1234 && c->ymm[0].q[0]==0x9876);
        xb_fninit(&c->fp);
        '''
    for value, sign in [(0, 128), (123456789012345678, 0), (999999999999999999, 128)]:
        digits = int(str(value), 16)
        yield f'xwrite(c,c->rcx,8,{digits & (2**64-1)}ull); xwrite(c,c->rcx+8,2,{(digits>>64)+sign*256});'
        yield emit('df21')
        yield f'CHECK((c->fp.st[c->fp.ftop].se>>8 & 128)=={sign});'
        yield f'CHECK(xb_fist(&c->fp,64)=={(-value if sign else value) % 2**64}ull);'
        yield emit('df71 10')
        yield 'CHECK(!memcmp(data,data+16,10) && c->fp.fempty==255);'
    yield 'xb_fild(&c->fp,1000000000000000000ll);'
    yield emit('df31')
    yield 'CHECK((c->fp.fsw&1) && data[7]==0xc0 && data[9]==255 && c->fp.fempty==255);'


def test_state(tmp_path):
    src = tmp_path/'state.c'
    src.write_text('\n'.join([
        PRELUDE, 'static void save(X64Cpu *c)'+emit('0fae01'),
        'static void restore(X64Cpu *c)'+emit('0fae09'),
        'static void check_state(X64Cpu *c) {', *adx(), *state_cases(), 'CHECK(1); }',
        '''int main(void) {
            X64Cpu cpu, *c=&cpu; x64_init(c); c->map=mapped;
            check_state(c); CHECK(!c->trap);
            c->rcx++; save(c); CHECK(c->trap==14 && c->rip==0x1000);
            c->rcx--; c->trap=0; xwrite(c,c->rcx+24,4,0x10000);
            restore(c); CHECK(c->trap==14 && c->fp.fempty==255);
            return 0;
        }''']))
    for compiler in gate.COMPILERS:
        gate.compile_c(tmp_path, compiler, [src, *(gate.SHARED/f'xb_x87{x}.c'
                        for x in ('', '_conv', '_num', '_trans'))])
        subprocess.run([tmp_path/'judge.exe'], check=True, cwd=tmp_path)
