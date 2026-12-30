"""Compare complete pre-dispatch state, guest bytes and dirty maps, including misses."""
from pathlib import Path
from struct import pack_into
import subprocess
import sys

from iced_x86 import Decoder

TARGET = Path(__file__).resolve().parents[1]
sys.path[:0]=[str(TARGET),str(TARGET/'tests'),str(TARGET/'port/tools')]
import validate as gate
from winx64.discover import Function
from x64.lift import translate, verified_leaf

CORE = TARGET/'port/runtime/core'


def block(raw, pc=0x1000):
    return Function(pc,'test',{i.ip:i for i in Decoder(64,bytes.fromhex(raw),ip=pc)})


def test_leaf_selection(tmp_path,monkeypatch):
    from test_pe64 import fixture, OPT, BASE
    from gen_win64_x64 import generate
    buf = fixture()
    for i in (0,1,10,13):
        pack_into('<II',buf,OPT+112+8*i,0,0)
    buf[0x1500:0x1505]=bytes.fromhex('488d040a c3')
    path=tmp_path/'demo.bin'
    path.write_bytes(buf)
    for mode,want in [('off',False),('auto',True),(f'{BASE+0x1500:x}',True),('1000',False)]:
        monkeypatch.setenv('W64_VERIFY_LEAVES',mode)
        gen=tmp_path/mode
        info=generate(path,gen)
        assert not info['hook_count'] and info['addons']=='off'
        count=sum((gen/u).read_text().count('x64_take_leaf') for u in info['units'])
        assert count==int(want)


def test_closed_leaf():
    for bad in ('e800000000','ff10','ffd1','7400','8b01','8901','4883ec08','50','f7f1',
                'cc','0f05','488d2401','90 '*20,'01c8 '*20):
        assert not verified_leaf(block(bad+' c3'))
    leaf = block('01c8 88cc c3')
    assert verified_leaf(leaf)
    leaf.entries = (0x1002,)
    assert not verified_leaf(leaf)
    # A memory operand after a base mutation cannot reuse the old address.
    for raw in ('488b0424 4883c408 488b0c24','488b0424 e800000000 488b0c24',
                '488b0424 65488b0c24','488b0424 488b0c04'):
        assert 'x64_window' not in translate(block(raw),threaded=True,arena=True)


def test_vector_boundaries():
    from x64.flags import dead_flags
    for op in ('0f57c1','660ffec1','c5fd70c11b','c5fdefc1'):
        code=block('01c8 '+op+' 39d0').code
        assert dead_flags(code,list(code),set())[0x1000]==0
    assert verified_leaf(block('0f57c1 0f57c2 c3'))
    assert verified_leaf(block('01c8 '*19+'c3'))
    assert verified_leaf(block('c3'))
    for op,observer in [('0f2ec1','xflags('),('c5f877','for(u32 k=0;'),
                        ('0f1002','c->map('),('e800000000','xpush(')]:
        body=translate(block('0f57c1 0f57c2 '+op),threaded=True)
        assert body.index('c->ymm[0].xmm=vx0;') < body.index(observer)
    code=block('01c8 c4e275b8c2 39d0').code
    assert dead_flags(code,list(code),set(),checked=True)[0x1000]==0
    assert 0x1000 not in dead_flags(code,list(code),set())


DRIVER = r'''
#include <assert.h>
int w_tls(Machine *m,u64 a){(void)m;(void)a;return 1;}
void w_notify(Machine *m,u32 a){(void)m;(void)a;}
void w_report(Machine *m){(void)m;}
Service w_hot(const WImport *a){(void)a;return NULL;}
u64 w_security(Machine *m,u32 a){(void)m;(void)a;return 0;}
u64 w_stream_method(Machine *m,u32 a){(void)m;(void)a;return 0;}
static u64 rng=17;
static u64 next_value(void){rng=rng*6364136223846793005ull+1;return rng;}
static void observe(X64Cpu *c){c->r12+=c->rax^c->rcx^c->rdx^c->flags^c->ymm[0].q[0]^c->ymm[1].q[2];}
static u8 *observed(X64Cpu *c,u64 a,u32 n,int wr){
    observe(c);
    return w_mapped(c,a,n,wr);
}
static Machine machines[2];
static u8 ram[2][12288],dirty[2][3];
static WEntry entries[]={{0x1000,caller},{0x2000,callee}};
static WProgram p;
static void run(int fast,int test,int seed,const X64Cpu *initial){
    Machine *m=&machines[fast];
    X64Cpu *c=&m->cpu;
    m->p=&p;m->ram=ram[fast];m->d.brk=ARENA64+sizeof ram[0];
    memset(dirty[fast],0,3);
    m->dirty_pages=(seed&1)?dirty[fast]:NULL;
    *c=*initial;c->context=m;c->map=seed%17? w_mapped:observed;
    if(!(seed%19)) c->tick=observe;
    c->rip=0x1000;
    c->rsp=ARENA64+4096-(seed%32);
    c->rdx=ARENA64+4096-(seed%128);
    c->rcx=1+seed%80;
    if(test<14){
        if(test==12) c->r8=c->rdx+4*c->rcx;
        if(test==10 && !(seed%127)){
            memset(c->ymm,0,sizeof c->ymm);
            c->fp.mxcsr=0; /* exact arithmetic with traps enabled takes the fallback */
        }
        blocks[test][fast](c);
        if(test==5) assert(!memcmp(c->ymm[0].b+16,initial->ymm[0].b+16,48));
        if(test==6 || test==9){
            for(int lane=2;lane<8;lane++) assert(c->ymm[0].q[lane]==0);
        }
        if(test==8 && !(seed%31)) assert(c->ymm[0].d[0]==0xffc0eef7u);
    }else{
        if(fast){
            assert(!w_advance(m,0));
            u32 count=w_advance(m,seed%5?2:1);
            assert(count==(c->tick || c->map!=w_mapped || !(seed%5)?1u:2u));
            if(count==1) w_step(m);
        }else{
            w_step(m);assert(c->rip==0x2000);w_step(m);
        }
        assert(c->rip==0x1005 && c->rsp==initial->rsp);
    }
}
int main(void){
    p.code=entries;p.ncode=2;
    for(int seed=0;seed<2500;seed++){
        X64Cpu initial;
        x64_init(&initial);
        for(int i=0;i<16;i++) initial.r[i]=next_value();
        initial.rsp=ARENA64+4096-seed%32;
        initial.flags=(u32)next_value();
        initial.fp.mxcsr|=(seed%4)<<13;
        if(seed&4) initial.fp.mxcsr|=0x8040;
        for(int r=0;r<16;r++) for(int k=0;k<8;k++) initial.ymm[r].q[k]=next_value();
        if(!(seed%23)) initial.ymm[1].d[0]=0x7f812345;
        if(!(seed%29)) initial.ymm[0].d[0]=0x80000000;
        if(!(seed%31)){
            initial.ymm[1].d[0]=0xffc0eef7u;
            initial.ymm[2].d[0]=0x7ff59dafu;
        }
        for(int j=0;j<15;j++){
            for(int i=3800;i<4600;i++) ram[0][i]=(u8)(next_value()>>32);
            memcpy(ram[1],ram[0],sizeof ram[0]);
            for(int f=0;f<2;f++) run(f,j,seed,&initial);
            assert(!memcmp(&machines[0].cpu,&machines[1].cpu,offsetof(X64Cpu,context)));
            assert(!memcmp(ram[0],ram[1],sizeof ram[0]));
            assert(!memcmp(dirty[0],dirty[1],3));
        }
    }
    return 0;
}
'''


def test_local_differential(tmp_path):
    bodies = [f'#include "{(CORE/"w64.h").as_posix()}"']
    pairs = []
    for j,raw in enumerate((
            '0fb602 4101c0 0fb64201 4101c1 4883c202 48ffc9',
            '448902 41ffc0 4883c204 48ffc9 4883f900',
            '0fb602 4901c0 4d0fafc3 48ffc2 48ffc9 4883f900',
            'f30f1002 0f57c1 f30f1102 4883c204 48ffc9',
            '488b442408 4801c8 4889442410 488b4c2410 00cc',
            # Unaligned SSE, VEX.128, AVX2 and FMA3 with dirty-page exits.
            '0f1002 f30f10c1 0fc6c01b 0f57c1 0f1102 4883c210 48ffc9',
            'c5fa6f02 c5f9efc1 c5fa7f02 4883c210 48ffc9',
            'c5fe6f02 c5fdfec1 c5fd70c01b c5fe7f02 4883c220 48ffc9',
            'c5fc1002 c4e275b8c2 c5fc1102 4883c220 48ffc9',
            # Partial scalar merge and overlapping VEX/legacy destinations.
            'c5fe6f02 c5f057c2 0f57c1 c5fe7f02 4883c220 48ffc9',
            'c5fc58c1 c4e275b8c2 c5fdefc3 48ffc9',
            '450f57fe f3450f10fd 66450ffefc 48ffc9',
            'f30f1002 0f57c1 f30f1102 4883c204 4c39c2',
            '01d0 0f58c1 0f59c2 39d0')):
        if j not in (4,13):
            raw += ' 75%02x' % (254-len(bytes.fromhex(raw)))
        f = block(raw)
        pair = []
        for fast in (False,True):
            label = f'body{j}_{int(fast)}'
            code = translate(f,threaded=True,arena=fast,cache=fast)
            assert ('x64_window' in code)==(fast and (j<10 or j==12))
            if j>=5:
                assert ('vx' in code)==fast
                if fast and j in (10,11):
                    assert 'do {' in code
            if j==12:
                assert ('remaining>=20' in code)==fast
            if j==13:
                assert ('mxcsr&0x1f80u' in code)==fast
            if fast and j in (1,2):
                assert 'if(done>=0)' in code
            bodies.append(code.replace('x64_1000',label))
            pair.append(label)
        pairs.append('{'+','.join(pair)+'}')
    bodies.append('static void (*blocks[][2])(X64Cpu*)={'+','.join(pairs)+'};')
    leaf = block('488d040a 88cc 4801c1 4989c8 c3',0x2000)
    call = block('e8fb0f0000')
    bodies.append(translate(leaf,threaded=True).replace('void x64_2000','X64_PART callee'))
    code = translate(call,threaded=True,leaves={leaf.start:verified_leaf(leaf)})
    assert 'x64_take_leaf' in code
    bodies.append(code.replace('void x64_1000','X64_PART caller'))
    source = tmp_path/'compare.c'
    source.write_text('\n'.join([*bodies,DRIVER]))
    for compiler in gate.COMPILERS:
        gate.compile_c(tmp_path,compiler,[source,*(CORE/f for f in ('machine.c','heap.c','space.c','import_log.c'))])
        subprocess.run([tmp_path/'judge.exe'],cwd=tmp_path,check=True,timeout=30)
