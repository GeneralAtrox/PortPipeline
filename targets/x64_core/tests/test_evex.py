"""Independent, bitwise SHA and EVEX instruction tests, including register aliases."""
from pathlib import Path
from random import Random
from struct import pack, unpack
import subprocess
import sys

CORE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(CORE.parent/'win64_x64'))
import validate as gate
from x64.decode import decode, Reg, K, name, size, number
from x64.lift import operation, Refusal
from x64.evex import WIDTH, MOVES
from fused64 import fused
from evex_reference import arithmetic, sha, words, join

# Synthetic instruction bodies, including mask destinations, high registers,
# immediate truncation, broadcast, aliasing, merging and zeroing.
CASES = """
62f2fd083fcc 62f2f5093fd2 62f2f5993f02 62f2f5293fc2 62f2f5a93f02 62f2f5393f02
62f2f5483fc2 62f2f5c93fca 62f2f5593f02 62f2f5d93f02 62f2f5093f02 62f2f5493f02
62f2f5083dc2 62f2f5093dd2 62f2f5a93d02 62f2f5393d02 62f2f5593d02 62f2f5c93dca
c4e37168c230 c4e3f568c230 c4e371680a30 c4e3f1680230 c4e375680230 c4e3f5680a30
8fe878c2c1ff 8fe878c3c100 8fe878c2c120 8fe878c30a81 8fe96892c1 8fe9e893c1
8fe968920a 8fe9e89312 8fe878c2c11f 8fe878c3c13f
62f17d087402 62f17d497402 c5f898c0 c4e1f898c0 c5fb93c0 c4e1fb93c0 c5fb92c8 c4e1fb92c8
62f17fa96f02 62f17f297f06 62f17f896f02 62f17f097f06 62f17f496f02 62f17f497f02
62f36d483f0a01 62f27d0900ca 62f1fd486f0a 62f1fd497f0a 62f27d485812
62e17d086ec6 62e17d087ec6 62a17500efc9 62e1fe487f12 62e16d40f6d8 62e26d4004d3
62e16d40f5d4 62f16d40feed 62b1754072f106 62a27e4835c0 62a37d2839c1ff
62a17d00fec1 62a17d0870c8ee 62b1f50073d020 62b3fd483be801 62f16d18ef22
62e1f508ebc0 62f3dd0825f296 62f3dd8925f2ca 62f35d0044c901 62e37d4044d210
62c1fd086fe0 62f25d0000d9 62e1f548ef0a 62f36d2038cf01 62e3ed483ac101
62f2fd48590a 62e36d4025c196 62e37d4839e703 62f2754050d9 62f27e2835e5
62f2fd487ce0 62727d487cd0 62f175c9fefa 62f1dd48d4e9 62f17e486f22 62727d4818de
62d25d4836c8 62f1754872d701 62f17c485bc1 c5f446c9 62d27d49920c91 62d17c4859db
62f17c4810c1 62f17c49110a 62f17c481012 62f17448c2d30e 62f17448c2e302
c5d441ca 62f1744958c2 62f174495cca 62f27d48b8cb 62f3fd49251296 62f1fe486f02
0f3accc500 0f3accc601 0f3accc502 0f3accc603 0f38c8f2 0f38c9ca 0f38cacc
0f38c828 0f38cbd1 0f38ccdc 0f38cdde
""".split()
BASE = 0x100000000
U64 = 2**64-1


def sample(i, seed):
    rng = Random(seed + i.code*1000)
    m = name(i)
    r = [rng.getrandbits(64) for _ in range(16)]
    z = [rng.randbytes(64) for _ in range(32)]
    k = [rng.getrandbits(64) for _ in range(8)]
    flags = 0xad7
    mem = rng.randbytes(64)
    if seed < 4:
        k[:] = [([0,U64,1,1<<63][seed])]*8
    if i.memory_base:
        r[number(i.memory_base)] = BASE
    if m=='vpmaxuq' and seed < 8:
        # Both orders across the sign bit, equal inputs and all mask modes.
        edge = [0, U64, 1<<63, (1<<63)-1, 0, 1, 1<<63, U64]
        left = edge[seed:]+edge[:seed]
        right = left if seed in (2,5) else left[::-1]
        z[number(i.op1_register)] = join(left,8)
        if i.op2_kind==K.MEMORY:
            mem = join(right,8)
        else:
            z[number(i.op2_register)] = join(right,8)
    if m=='vgatherdps':
        r[number(i.memory_base)] += 32
        z[number(i.memory_index)] = join(rng.randrange(-8,8) for _ in range(16))
    if m in ('vaddps','vmulps','vsubps','vfmadd231ps','vcmpps'):
        for j in range(i.op_count):
            if Reg.is_vector_register(i.op_register(j)):
                z[number(i.op_register(j))] = pack('<16f',*(rng.randrange(-8191,8192)/16 for _ in range(16)))
        if i.memory_base:
            mem = pack('<16f',*(rng.randrange(-8191,8192)/16 for _ in range(16)))
    if m=='vfmaddps' and seed==0:
        # Cancellation, halfway ties (both parities), and negative zero.
        for j,values in enumerate(((0x3f800001,0x3f800000,0x3f800001,0x80000000),
                                   (0x3f7ffffe,0x3f800000,0x3f800000,0x3f800000),
                                   (0xbf800000,0x33800000,0x33800000,0x80000000)),1):
            if i.op_kind(j)==K.MEMORY:
                mem = join(values)+mem[16:]
            else:
                a = number(i.op_register(j))
                z[a] = join(values)+z[a][16:]
    if m=='vpcmpeqb':
        mem = bytes(a if rng.randrange(2) else b for a,b in zip(z[number(i.op1_register)],mem))

    def snapshot():
        return join(r+k,8)+b''.join(z)+mem+pack('<I',flags)

    def val(j):
        reg = i.op_register(j)
        n = size(i,j)
        if i.op_kind(j)==K.MEMORY:
            return mem[:n]
        if Reg.is_vector_register(reg):
            return z[number(reg)][:n]
        if Reg.is_k(reg):
            return join([k[Reg.number(reg)]],8)
        return join([r[number(reg)]],n)

    initial = snapshot()
    a = i.op0_register
    src = val(1)
    dst = Reg.number(a) if a else None
    n = size(i,0)
    mask = k[Reg.number(i.op_mask)] if i.has_op_mask else U64
    imm = i.immediate8
    if m.startswith('sha'):
        z[dst] = sha(m,z[dst],src,z[0],imm)+z[dst][16:]
    elif m.startswith('kmov'):
        v = int.from_bytes(src,'little') % (2**32 if m=='kmovd' else 2**64)
        (k if Reg.is_k(a) else r)[dst] = v
    elif m.startswith('kortest'):
        top = 65535 if m=='kortestw' else U64
        v = (k[dst]|k[Reg.number(i.op1_register)])&top
        flags = (flags&~0x8d5) | (64 if not v else int(v==top))
    elif m in ('kandw','kxnorw'):
        x,y = (int.from_bytes(val(j),'little') for j in (1,2))
        k[dst] = (x&y if m=='kandw' else ~(x^y)) % 65536
    elif m in ('vpcmpeqb','vpcmpb','vcmpps'):
        y = val(2)
        if m=='vcmpps':
            x,y = unpack('<16f',src), unpack('<16f',y)
            pred = [a<=b if imm==2 else a>b for a,b in zip(x,y)]
        elif m=='vpcmpeqb':
            pred = [a==b for a,b in zip(src,y)]
        else:
            pred = [a<b for a,b in zip(words(src,1,True),words(y,1,True))]
        k[dst] = sum(v<<j for j,v in enumerate(pred)) & mask
    elif m=='vmovd':
        if Reg.is_gpr(a):
            r[number(a)] = words(src)[0]
        else:
            z[dst] = src[:4]+bytes(60)
    else:
        store = i.op0_kind==K.MEMORY
        old = mem if store else z[dst]
        w = MOVES.get(m,WIDTH.get(m,4))
        if m=='vpmovqd':
            n = size(i,1)//2
        if m.startswith('vmov'):
            result = src
        elif m=='vfmaddps':
            result = join(fused(x,y,z,32) for x,y,z in zip(words(src),words(val(2)),words(val(3))))
            if seed==0:
                assert words(result)[:4]==[0xa8800000,0x3f800000,0x3f800002,0x80000000]
        elif m in ('vprotd','vprotq'):
            width = 4 if m=='vprotd' else 8
            counts = [imm]*(n//width) if i.op2_kind==K.IMMEDIATE8 else words(val(2),width,True)
            # A rotation is a cyclic slice of two copies of the bit string.
            result = b''
            for x,s in zip(words(src,width),counts):
                bits = format(x,f'0{width*8}b')
                start = s % len(bits)
                result += int((bits*2)[start:start+len(bits)],2).to_bytes(width,'little')
        elif m=='vpslld' and i.op2_kind!=K.IMMEDIATE8:
            shift = min(32,int.from_bytes(val(2)[:8],'little'))
            result = join(v<<shift for v in words(src))
        elif m=='vgatherdps':
            offsets = words(z[number(i.memory_index)][:n],4,True)
            result = join(words(mem)[8+x] for x in offsets)
            k[Reg.number(i.op_mask)] = 0
        elif 'broadcast' in m:
            unit = 8 if m.endswith('q') else 4
            result = src[:unit]*(n//unit)
        else:
            y = val(2) if i.op_count>2 and i.op2_kind!=K.IMMEDIATE8 else src
            if i.is_broadcast:
                y *= n//len(y)
            result = arithmetic(m,old[:n],src,y,imm)
        assert len(result)==n
        merged = bytes(v if mask&(1<<(j//w)) else 0 if i.zeroing_masking else old[j]
                       for j,v in enumerate(result))
        if store:
            mem = merged+mem[n:]
        else:
            z[dst] = merged+bytes(64-n)
    return initial+snapshot()


C = r'''
#include "x64_cpu.h"
#include <stdio.h>
static u8 data[64];
static u32 limit=64;
static u8 *map(X64Cpu *c,u64 a,u32 n,int wr){
    (void)c;(void)wr;
    if(n>limit || a-0x100000000ull>limit-n) abort();
    return data+(a-0x100000000ull);
}
static void run(X64Cpu *c,u32 id){
    switch(id){
    CASES
    default: abort();
    }
}
static void check(FILE *f,void *p,size_t n,u32 j,int expected){
    u8 buf[2048];
    if(fread(buf,1,n,f)!=n) abort();
    if(!expected) memcpy(p,buf,n);
    else if(memcmp(p,buf,n)){
        for(unsigned t=0;t<n;++t) if(((u8*)p)[t]!=buf[t]){
            fprintf(stderr,"case %u seed %u size %zu byte %u got %u wanted %u\n",
                    j/COUNT,j%COUNT,n,t,((u8*)p)[t],buf[t]);exit(1);
        }
    }
}
int main(void){
    X64Cpu probe;
    x64_init(&probe);probe.map=map;
    limit=1;
    PROBES
    limit=64;
    FILE *f=NULL;
    if(fopen_s(&f,"ev.bin","rb")) return 2;
    for(u32 j=0;j<TOTAL;++j){
        X64Cpu c;
        x64_init(&c);c.map=map;
        for(int after=0;after<2;++after){
            check(f,c.r,sizeof c.r,j,after);check(f,c.k,sizeof c.k,j,after);
            check(f,c.zmm,sizeof c.zmm,j,after);check(f,data,sizeof data,j,after);
            check(f,&c.flags,4,j,after);
            if(!after) run(&c,j/COUNT);
        }
        if(c.trap) return 3;
        printf("%08x\n",c.fp.mxcsr);
    }
    fclose(f);return 0;
}
'''


def run_matrix(tmp_path, forms, reference, count, probes, template=C):
    cases = []
    with (tmp_path/'ev.bin').open('wb') as stream:
        for j,raw in enumerate(forms):
            i = decode(bytes.fromhex(raw),ip=0x1000)
            cases.append(f'case {j}: {{ {operation(i)} }} break;')
            for seed in range(count):
                stream.write(reference(i,seed))
    src = tmp_path/'ev.c'
    src.write_text(template.replace('CASES','\n'.join(cases)).replace('COUNT',str(count))
                   .replace('TOTAL',str(len(cases)*count)).replace('PROBES',probes))
    compare_matrix(tmp_path,src,[decode(bytes.fromhex(raw)) for raw in forms],count)


def compare_matrix(tmp_path,src,instructions,count):
    # GPR, ZMM, mask, RAM and RFLAGS bytes are checked against the same
    # Python record in every build. Compare sticky FP status across builds too.
    expected = None
    for compiler in gate.COMPILERS:
        for opt in ('O1','O2'):
            gate.compile_c(tmp_path,compiler,[src],opt=opt)
            run = subprocess.run([tmp_path/'judge.exe'],cwd=tmp_path,capture_output=True,text=True)
            if run.stderr.startswith('case '):
                index = int(run.stderr.split()[1])
                raise AssertionError(f'{compiler} {opt} {instructions[index]} {run.stderr}')
            assert run.returncode==0,run.stderr
            status = run.stdout.splitlines()
            assert len(status)==len(instructions)*count
            if expected is None:
                expected = status
            for j,(got,want) in enumerate(zip(status,expected)):
                assert got==want,(compiler,opt,instructions[j//count],j%count,got,want)


def test_evex_sha(tmp_path):
    run_matrix(tmp_path, CASES, sample, 144, f'''
    probe.rdx=0x100000000ull;probe.k[1]=1;data[0]=73;
    run(&probe,{CASES.index('62f17fa96f02')});
    if(probe.zmm[0].q[0]!=73) return 4;
    probe.k[1]=0;probe.rdx=0;
    run(&probe,{CASES.index('62f17f297f06')});
    run(&probe,{CASES.index('62f2f5593d02')});
    run(&probe,{CASES.index('62f2f5a93d02')});
    run(&probe,{CASES.index('62f2f5593f02')});
    run(&probe,{CASES.index('62f2f5a93f02')});
    probe.rdx=1;
    run(&probe,{CASES.index('62f1fd486f0a')});
    if(probe.trap!=14 || probe.rip!=0x1000) return 5;
    ''')


def width_forms():
    from test_crucible_evex import encodings
    from iced_x86 import Encoder
    for raw in dict.fromkeys(encodings(names=set(WIDTH)|set(MOVES)|{"vgatherdps"})):
        i = decode(bytes.fromhex(raw))
        try:
            operation(i)
        except Refusal:
            # Some instructions only implement the unmasked memory form.
            i.op_mask = 0
            try:
                operation(i)
            except Refusal:
                continue
        for zero in range(2 if i.has_op_mask and i.op_code().can_use_zeroing_masking
                          and i.op0_kind==K.REGISTER else 1):
            i.zeroing_masking = bool(zero)
            controls = (i.immediate8,)
            if name(i) in ('vpslld','vpsrlq'):
                controls = (0,31,32,63,64,255)
            if name(i)=='vpclmulqdq':
                controls = (0,1,16,17,255)
            for imm in controls:
                if i.op_kind(i.op_count-1)==K.IMMEDIATE8:
                    i.immediate8 = imm
                enc = Encoder(64)
                enc.encode(i,0x1000)
                yield enc.take_buffer().hex()


def test_widths(tmp_path):
    forms = list(dict.fromkeys(width_forms()))
    assert len(forms)==875
    run_matrix(tmp_path,forms,sample,20,'(void)probe;')
