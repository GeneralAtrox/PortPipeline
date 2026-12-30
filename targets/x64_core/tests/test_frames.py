"""Register frames against the canonical emitter, from random complete states.

W64_FRAME_CORPUS names PE files to decode passively. Their parts are translated
both ways and compared, never loaded. Without it a fixed instruction set runs.
Guest addresses hash into one RAM block, so real code can run from any state.
"""
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import random
import subprocess
import sys

from iced_x86 import Decoder
import pytest

CORE = Path(__file__).resolve().parents[1]
WIN = CORE.parent/'win64_x64'
sys.path[:0] = [str(WIN),str(WIN/'port/tools')]
import validate as gate
from winx64.discover import Function, Discovery
from winx64.pe import PE
from x64.decode import K, Flow, name
from x64.spin import spins
from x64.lift import translate, Refusal

HEADER = r'''
#include <stdlib.h>
#include <setjmp.h>
_Noreturn void t_abort(void);
#define abort() t_abort()
struct X64Cpu;
unsigned char *t_map(struct X64Cpu *,unsigned long long,unsigned,int);
#define X64_SCALAR_MAP t_scalar
#define X64_VIEW_PTR(v,a,n,wr) t_map((v)->cpu,a,n,wr)
#include "x64_cpu.h"
static __inline u8 *t_scalar(X64Cpu *c,u64 a,u32 n,int wr){return t_map(c,a,n,wr);}
static __inline X64View x64_view(X64Cpu *c){X64View v={0};v.cpu=c;return v;}
typedef struct Pair {void (*plain)(X64Cpu*),(*framed)(X64Cpu*);u64 entry;const u64 *at;unsigned count;} Pair;
'''
DRIVER = r'''
#include <stdio.h>
enum {SIZE=1<<14};
static u8 ram[2][SIZE];
static X64Cpu cpu[2],start;
static jmp_buf escape;
static int side,calls;
static u64 seed=88172645463325252ull;
void t_abort(void){longjmp(escape,1);}
u8 *t_map(X64Cpu *c,u64 a,u32 n,int wr)
{
    (void)c;(void)n;(void)wr;
    if(++calls>3000) longjmp(escape,2);
    return ram[side]+(a^(a>>19)^(a>>37))%(SIZE-1024);
}
void xb_x87_stop(XbCpu *c,const char *why){(void)c;(void)why;t_abort();}
u32 rd16(u32 a){(void)a;t_abort();}
u32 rd32(u32 a){(void)a;t_abort();}
void wr16(u32 a,u32 v){(void)a;(void)v;t_abort();}
void wr32(u32 a,u32 v){(void)a;(void)v;t_abort();}
static u8 *mapped(X64Cpu *c,u64 a,u32 n,int wr){return t_map(c,a,n,wr);}
static u64 next(void){seed^=seed<<13;seed^=seed>>7;seed^=seed<<17;return seed;}
static u64 number(void)
{
    static const u32 odd[]={0,0x80000000u,0x7f800000u,0xff800000u,0x7fc00000u,0xffc12345u,0x7f812345u,1,0x3f800000u,0x00800000u};
    u64 v=next();
    float f;
    switch(next()%6){
    case 0: return v;
    case 1: return v&255;
    case 2: return odd[v%10]|(u64)odd[(v>>8)%10]<<32;
    case 3: {double d=(double)(s64)(v>>40)/64;memcpy(&v,&d,8);return v;}
    case 4: return 0ull-(v&4095);
    default: f=(float)(s32)(v>>48)/16;{u32 b;memcpy(&b,&f,4);return b|(u64)b<<32;}
    }
}
extern const Pair pairs[];
extern const unsigned npairs;
/* Both emitters share helpers. Compare each successful guest state and the
   position of each stop across toolchains too. Omit host pointers/padding. */
static u64 digest=14695981039346656037ull;
static void absorb(const void *data,size_t bytes)
{
    const u8 *p=data;
    for(size_t i=0;i<bytes;i++) digest=(digest^p[i])*1099511628211ull;
}
int main(int argc,char **argv)
{
    unsigned rounds=argc>1?(unsigned)atoi(argv[1]):64,stops=0,checks=0,bad=0;
    for(unsigned k=0;k<npairs;k++) for(unsigned j=0;j<rounds;j++){
        x64_init(&start);
        for(int r=0;r<16;r++) start.r[r]=number();
        for(int r=0;r<16;r++) for(int q=0;q<8;q++) start.ymm[r].q[q]=number();
        start.flags=((u32)next()&0x8d5u)|2u;
        start.fp.mxcsr=0x1f80u|((u32)next()&0xe07fu);
        if(!(next()%16)) start.fp.mxcsr&=~0x1f80u|((u32)next()&0x1f80u);
        if(next()%3) start.fp.mxcsr&=~0xe040u;
        start.rip=j%2?pairs[k].at[next()%pairs[k].count]:pairs[k].entry;start.map=mapped;
        for(int b=0;b<SIZE;b+=8){u64 v=number();memcpy(ram[0]+b,&v,8);}
        memcpy(ram[1],ram[0],SIZE);
        volatile int why[2]={0,0};
        for(side=0;side<2;side++){
            cpu[side]=start;calls=0;
            u32 host=_mm_getcsr()&~63u;
            _mm_setcsr(host);
            int code=setjmp(escape);
            if(!code) (side?pairs[k].framed:pairs[k].plain)(&cpu[side]);
            else why[side]=code;
            if(!code && (_mm_getcsr()&0xffc0u)!=(host&0xffc0u)){printf("host csr %llx\n",pairs[k].entry);return 1;}
            _mm_setcsr(host);
        }
        checks++;
        /* Host padding inside an x87 slot is not guest state. */
        for(int f=0;f<2;f++) for(int r=0;r<8;r++){
            XbF80 v=cpu[f].fp.st[r];
            memset(&cpu[f].fp.st[r],0,sizeof v);
            cpu[f].fp.st[r].sig=v.sig;cpu[f].fp.st[r].se=v.se;
        }
        /* Compare stop positions across parts. Instruction-level FP traps
           and the faulting state are checked by the native hardware matrix. */
        if(!why[0]!=!why[1]){printf("exit %llx %d %d round %u\n",pairs[k].entry,why[0],why[1],j);bad++;break;}
        int stopped=!!why[0];
        absorb(&stopped,sizeof stopped);
        if(stopped){stops++;continue;}
        absorb(&cpu[0],offsetof(X64Cpu,context));
        absorb(ram[0],SIZE);
        if(memcmp(&cpu[0],&cpu[1],offsetof(X64Cpu,context)) || memcmp(ram[0],ram[1],SIZE)){
            printf("mismatch %llx round %u\n",pairs[k].entry,j);
            u64 *a=(u64*)&cpu[0],*b=(u64*)&cpu[1];
            for(unsigned q=0;q<offsetof(X64Cpu,context)/8;q++) if(a[q]!=b[q]) printf(" +%u %llx %llx\n",8*q,a[q],b[q]);
            for(int q=0;q<SIZE;q++) if(ram[0][q]!=ram[1][q]){printf(" ram %x\n",q);break;}
            bad++;
            break;
        }
    }
    printf("%u parts %u checks %u stopped %u mismatches %016llx\n",npairs,checks,stops,bad,digest);
    return bad!=0;
}
'''
# Finite register-only loops plus diamonds with observable status reads.
CROSS = (
    'b911000000 01d0 eb00 83e901 75f7 85c0 c3',
    'b909000000 11d0 eb00 ffc9 75f8 19d3 c3',
    'b909000000 19d0 eb00 ffc9 75f8 11d3 c3',
    '01c8 eb00 9c 5a 31c0 c3',
    '29d0 7404 01d1 eb02 29d1 85c0 c3',
    '39c8 7204 01d0 eb02 11d0 0f92c1 31d2 c3',
    '01d0 eb00 83f800 7402 89d1 85d2 c3',
    '01d0 eb00 0f90c1 9f 31d2 c3',
)
FIXED = CROSS + ('488b4108 f30f1002 f30f590501000000 f30f1102 4883c204 483bd1 72e9 0f2fc1 7702 ffc0 '
         'f04883410801 48f7f9 660f28c1 0f12c8 0f94c0 c3',
         '39c8 7c02 29c8 0f4fc2 85c9 0f9ec2 38cc 0f9fc1 6601d8 7802 f7d8 0f48c1 c3',
         '660f58c1 f20f58c2 f20f5cd0 660f5ec1 660f59c2 f20f51c9 0f58c1 f30f5cc2 0f5ec1 f30f51d1 c3',
         'f30f5dc1 f30f5fc2 660f2ec1 7a02 7302 ffc0 0f2ec2 0f97c1 f20f5ac1 f30f5ac8 f20f2cc0 f3480f2ad0 c3',
         'c5f877 c5fc58c1 c4e275b8c2 c5f857c1 c5fa58d1 c5fe7f02 c5f877 c3',
         'f30f1002 f20f104108 0f1602 0f1741 08 660f1202 0f16c1 f30f10ca f20f10d1 0f11 02 c3',
         '50 53 4883ec20 48894c2408 488b442408 f00fb10a f00fc102 8702 4883c420 5b 58 c9 c3',
         '48f7e9 f7e1 480fafc2 99 f7f9 480fbdc1 0fbcc2 d3e0 48c1f803 0fa4c205 11c8 19d1 f5 f8 c3',
         'd9442408 d9c0 dec1 f30f58c1 dd5c2410 0fae5c2420 f30f58c2 0fae542420 c3',
         'fc 0fa2 f30f58c1 0f31 b904000000 f348ab b903000000 f3a4 c3',
         '830101 b801000000 850a 4883c428 c3',
         '0f1002 410f59c0 410f58c9 0f2ec1 0f9ac0 31d2 7a02 ffc0 440f59c9 c3',
         'f30f5ec1 d9442408 d9c0 d8c9 8b442410 d9fc ffc0 d95c2418 f30f58c2 d9442418 85c0 7404 d9e8 dec1 '
         'dd5c2420 0fae5c2428 dfe0 f30f59c1 0fae5c242c c3',
         '0f58c1 ffc6 8b01 a801 75fa 01f0 89c2 8611 84d2 75f8 f390 3b01 72fa 0f9cc0 c3',
         '4983c701 410fb607 0fbed8 83eb30 83fb09 7604 3845dc 90 0fbf11 480fbec1 4863d9 c3')


def fixed():
    for j,raw in enumerate(FIXED):
        pc = 0x1000*(j+1)
        code = {i.ip:i for i in Decoder(64,bytes.fromhex(raw),ip=pc)}
        waits = spins(code)
        yield Function(pc,'fixed',code,entries=tuple(code[a].near_branch_target for a in waits),spins=waits)


def bounded(f):
    """Every cycle must touch memory, because only the map counts steps."""
    state = {}
    def visit(pc):
        stack = [(pc,None)]
        while stack:
            at,it = stack.pop()
            if it is None:
                if at not in f.code or state.get(at)==2:
                    continue
                if state.get(at)==1:
                    return False
                i = f.code[at]
                mem = any(i.op_kind(j)!=K.REGISTER and K.MEMORY_SEG_SI<=i.op_kind(j)<=K.MEMORY
                          for j in range(i.op_count)) and name(i)!='lea'
                if mem:
                    state[at] = 2
                    continue
                state[at] = 1
                edges = list(f.switches.get(at,()))
                if i.flow_control in (Flow.CONDITIONAL_BRANCH,Flow.UNCONDITIONAL_BRANCH):
                    edges.append(i.near_branch_target)
                if i.flow_control in (Flow.NEXT,Flow.CONDITIONAL_BRANCH):
                    edges.append(i.next_ip)
                it = iter(edges)
            for t in it:
                stack.append((at,it))
                stack.append((t,None))
                break
            else:
                state[at] = 2
        return True
    return all(visit(pc) for pc in f.code)


def corpus(paths, count):
    """Cover rare mnemonics first, then sample evenly."""
    from gen_win64_x64 import partitions
    parts, seen = [], Counter()
    rng = random.Random(1)
    for path in paths:
        pe = PE(Path(path).read_bytes())
        def consume(f):
            for part in partitions(f):
                forms = {(name(i),i.op0_kind==K.MEMORY,i.op1_kind==K.MEMORY) for i in part.code.values()}
                rare = min(seen[x] for x in forms)<6
                if (rare or rng.random()<.02) and bounded(part):
                    seen.update(forms)
                    parts.append((rare,part))
        Discovery(pe,consume)
    parts.sort(key=lambda v:not v[0])
    return [p for _,p in parts[:count]]


def test_real_and_fixed_parts(tmp_path):
    paths = [p for p in os.environ.get('W64_FRAME_CORPUS','').split(';') if p]
    parts = [*fixed(),*(corpus(paths,int(os.environ.get('W64_FRAME_PARTS','600'))) if paths else ())]
    rows, bodies = [], []
    for k,f in enumerate(parts):
        try:
            plain = translate(f,threaded=True,cache=False).replace(f'x64_{f.start:x}(',f'p{k}(',1)
        except Refusal:
            continue
        framed = translate(f,threaded=True,static=lambda va,n,write:None)
        bodies.append(plain+'\n'+framed.replace(f'x64_{f.start:x}(',f'f{k}(',1))
        rows.append((k,f.start,sorted({f.start,*f.entries})))
    (tmp_path/'pair.h').write_text(HEADER)
    sources = []
    for j in range(0,len(bodies),100):
        path = tmp_path/f'part{j}.c'
        path.write_text('#include "pair.h"\n'+'\n'.join(bodies[j:j+100]))
        sources.append(path)
    table = '#include "pair.h"\n'+''.join(f'void p{k}(X64Cpu*);void f{k}(X64Cpu*);\n' for k,_,_ in rows)
    table += ''.join(f'static const u64 a{k}[]={{{",".join(f"0x{a:x}ull" for a in at)}}};\n' for k,_,at in rows)
    table += 'const Pair pairs[]={'+','.join(f'{{p{k},f{k},0x{pc:x}ull,a{k},{len(at)}}}' for k,pc,at in rows)
    (tmp_path/'table.c').write_text(table+f'}};\nconst unsigned npairs={len(rows)};\n'+DRIVER)
    def check(compiler):
        folder = tmp_path/compiler
        folder.mkdir()
        gate.compile_c(folder,compiler,[tmp_path/'table.c',*sources,*KERNELS])
        run = subprocess.run([folder/'judge.exe',os.environ.get('W64_FRAME_ROUNDS','200')],
                             capture_output=True,text=True,timeout=300)
        print(compiler,run.stdout,flush=True)
        return run
    chosen = os.environ.get('W64_FRAME_COMPILERS')
    results = {}
    with ThreadPoolExecutor(min(2,int(os.getenv('W64_FRAME_JOBS','2')))) as pool:
        compilers = chosen.split(',') if chosen else gate.COMPILERS
        for compiler,run in zip(compilers,pool.map(check,compilers)):
            assert not run.returncode and ' 0 mismatches' in run.stdout, run.stdout
            results[compiler] = run.stdout
    assert len(set(results.values()))==1, results


KERNELS = [CORE.parent/f'x86_core/runtime/xb_x87{x}.c' for x in ('','_num','_conv','_trans')]


def test_scalar_nan_exceptions(tmp_path):
    """COMISS signals on either NaN, UCOMISS only on a signaling NaN."""
    source = tmp_path/'scalar.c'
    source.write_text(r'''
#include "x64_cpu.h"
#include <assert.h>
static volatile u32 inputs[]={0xffffffff,0x7f812345,0x80000000,0x3f800000};
int main(void)
{
    /* Reproduced at part 0x1400199a1, round 94: -0 vs 0xffffffff,
       MXCSR 0x0c10. The invalid exception is unmasked in guest state. */
    for(int j=0;j<4;j++) for(int signal=0;signal<2;signal++) for(int mask=0;mask<2;mask++){
        X64Cpu c;
        x64_init(&c);
        c.fp.mxcsr=0xc10u|(mask?0x80u:0);
        __m128 a=_mm_castsi128_ps(_mm_cvtsi32_si128((int)inputs[2]));
        __m128 b=_mm_castsi128_ps(_mm_cvtsi32_si128((int)inputs[j]));
        u32 old=xb_mx_begin(&c.fp);
        u32 flags=signal?xsse_comiss(a,b):xsse_ucomiss(a,b);
        u32 fault=xb_mx_end(&c.fp,old);
        u32 invalid=(j==1 || (j==0 && signal));
        assert(flags==(j<2?0x45u:j==2?0x40u:1u));
        assert(c.fp.mxcsr==(0xc10u|(mask?0x80u:0)|invalid));
        assert(fault==(mask?0:invalid) && _mm_getcsr()==old);
    }
    return 0;
}
''')
    for compiler in gate.COMPILERS:
        gate.compile_c(tmp_path,compiler,[source])
        subprocess.run([tmp_path/'judge.exe'],cwd=tmp_path,check=True,timeout=15)


def test_condition_boundaries():
    """No operand pair survives a label, a call or another flag writer."""
    def body(raw):
        return translate(Function(0x1000,'t',{i.ip:i for i in Decoder(64,bytes.fromhex(raw),ip=0x1000)}),
                         threaded=True,static=lambda va,n,write:None)
    assert 'fa<fb' in body('39c8 7200 c3')
    assert 'xcond(c,2)' in body('39c8 01d1 7200 c3')
    assert 'xcond(c,4)' in body('39c8 eb00 7400 c3')
    assert 'xcond(c,10)' in body('39c8 7a00 c3')
    assert body('f30f58c1 f30f58c1 c3').count('xmx_enter') == 1


def test_xmm_source_only():
    def emit(raw):
        code = {i.ip:i for i in Decoder(64,bytes.fromhex(raw+' c3'),ip=0x1000)}
        return translate(Function(0x1000,'test',code),threaded=True,static=lambda *_:None)

    body = emit('660ffec1')
    assert 'c->ymm[1].xmm=cpu->ymm[1].xmm;' in body
    assert 'cpu->ymm[1].xmm=c->ymm[1].xmm;' not in body
    assert 'cpu->ymm[0].xmm=c->ymm[0].xmm;' in body
    assert 'cpu->ymm[1].xmm=c->ymm[1].xmm;' in emit('660ffec1 660ffec8')
    assert 'cpu->ymm[1]=c->ymm[1];' in emit('660ffec1 c5f1efc9')
