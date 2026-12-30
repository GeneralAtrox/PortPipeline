"""Status reads survive internal and external control-flow edges."""
from pathlib import Path
import sys
from iced_x86 import Decoder

CORE = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(CORE.parent/'win64_x64'))
import validate as gate
from winx64.discover import Function
from unicorn64 import Interpreter, vector
from x64.lift import translate
from x64.flags import dead_flags


def body(raw, j=0):
    ip = 0x140000000+j*4096
    buf = bytes.fromhex(raw+' c3')
    return Function(ip,'test',{i.ip:i for i in Decoder(64,buf,ip=ip)}),buf


def test_barriers_and_masks():
    for middle in ('9c','e800000000','ffd0','7402','cc','0f0b','f7f1','8b01','8911','0f01d0'):
        f,_ = body('01c8 '+middle+' 31c0')
        assert f.start not in dead_flags(f.code,sorted(f.code),set())
    for middle,mask in [('9f',0xd5),('0f42c2',1),('0f94c2',64),('d1d0',1),('d1d8',1),
                        ('660f38f6c2',1),('f30f38f6c2',2048),('11d0',1),('19d0',1)]:
        f,_ = body('01c8 '+middle+' 31c0')
        assert dead_flags(f.code,sorted(f.code),set())[f.start]==mask
    f,_ = body('39c8 31c0')
    assert 'X_SUB' not in translate(f)
    f.entries = (f.start+2,)
    assert 'X_SUB' in translate(f,threaded=True)


def test_flag_sequences(tmp_path):
    sequences = [
        '01c8 ffc2', '01c8 0f42c2 31d2', '29d0 0f94c1 83c201', '01c8 9f 31d2',
        '01c8 11d0 01d1', '29d0 19c1 01c2', '01c8 d1d2 29d0', '29d0 d1d9 01c8',
        '01c8 d3e2', '01c8 9c 5a 29c8', '01c8 7502 31c0', '01c8 0f90c2 31c0',
        '4801c8 4883c0ff 48f7d8 48ffc1', '00cc 10d0 28c8', '6601c8 66ffc8 6631d1',
        '21c8 09d0 31c8 01ca', '39c8 85d2 29ca', '01c8 f9 ffc2', '01c8 9e 0f90c2 31c0',
    ]
    group = []
    with (tmp_path/'vectors.bin').open('wb') as stream:
        for j,raw in enumerate(sequences):
            f,buf = body(raw,j)
            group.append(f)
            vm = Interpreter({f.start:buf},{})
            for seed in range(40):
                a = vector(f.start,seed,{})
                a.regs[0] = ((1 << (8*(1<<(seed%4))))-1 - seed//8)
                a.regs[1] = [0,1,31,32,63,64,2**64-1,0x80000001][seed%8]
                a.regs[17] |= seed&1
                gate.record(stream,j,gate.mask(f),a,vm.run(a))
    gate.run_judge(tmp_path,group,len(group)*40)


def test_framed_edges():
    for tail, expected in [('85c0',0), ('11d0 31c0',1), ('19d0 31c0',1),
                           ('9c 58',None), ('ffd0',None), ('ffe0',None), ('eb30',None)]:
        f,_ = body('01c8 eb00 '+tail)
        blocks = {f.start, f.start+4}
        def solve(**kw):
            return dead_flags(f.code, sorted(f.code), blocks, **kw).get(f.start)
        assert solve(checked=True) == expected
        assert solve(checked=True, spins={f.start+2}) is None
        assert solve() is None  # tick at label
    f,_ = body('01d0 eb00 11c8 ffc9 75fa 85c0')
    live = dead_flags(f.code, sorted(f.code), {f.start+4}, checked=True)
    assert live[f.start] == live[f.start+4] == 1
    assert live[f.start+6] == 64


def test_cross_block_oracle(tmp_path):
    import subprocess
    from test_frames import CROSS, KERNELS
    # The only memory operations in CROSS are on the stack. Keep the
    # judge's page mapper for both the RET and PUSHFQ accesses.
    sources = ['''#define X64_VIEW_PTR(v,a,n,w) (v)->cpu->map((v)->cpu,a,n,w)
#include "x64_cpu.h"
static X64View x64_view(X64Cpu *c){X64View v={0};v.cpu=c;return v;}''']
    names = []
    with (tmp_path/'vectors.bin').open('wb') as stream:
        for j,raw in enumerate(CROSS):
            f,buf = body(raw.removesuffix(' c3'),j)
            sources.append(translate(f,threaded=True,static=lambda *args:None))
            names.append(f'x64_{f.start:x}')
            vm = Interpreter({f.start:buf},{})
            for seed in range(64):
                a = vector(f.start,seed,{})
                a.regs[17] |= seed&1
                a.regs[0] = [0,1,0x7fffffff,0x80000000,0xffffffff,a.regs[0]][seed%6]
                a.regs[2] = [1,0,0xffffffff,a.regs[2]][seed%4]
                gate.record(stream,j,gate.mask(f),a,vm.run(a))
    sources.append('void (*const slices[])(X64Cpu*)={'+','.join(names)+'};')
    sources.append(f'const u32 slice_count={len(names)};')
    source = tmp_path/'cfg.c'
    source.write_text('\n'.join(sources))
    for compiler in gate.COMPILERS:
        gate.compile_c(tmp_path,compiler,[source,gate.RUNTIME/'judge.c',*KERNELS])
        with (tmp_path/'vectors.bin').open('rb') as stream:
            result = subprocess.run([tmp_path/'judge.exe'],stdin=stream,capture_output=True,
                                    text=True,timeout=30,check=True)
        print(compiler,result.stdout.strip())
        assert result.stdout.strip()==f'{64*len(names)} vectors, 0 FAIL'
