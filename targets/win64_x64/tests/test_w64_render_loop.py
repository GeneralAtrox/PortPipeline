"""Exercise production fault boundaries, including a COM call through [rax+16]."""
import hashlib
import subprocess

from test_w64_locals import CORE, DRIVER, block, gate, translate
from gen_win64_x64 import chunks

# 4 shuffled vectors, indexed output, AVX2 integer lanes and packed FMA.
RAW = ('0f2802 0f285a10 0f286220 0f286a30 0fc6c01b 0f59c1 0f58c3 '
       '0fc6e41b 0f59e2 0f58e5 0f58c4 0f11040a '
       'c5fc104240 c5fdfec6 c4e275b8c2 c5fc114c0a20 c5fc11440a40 '
       '488b03 ff5010')

RUN = r"""
#include <windows.h>
static Machine machine;
static __declspec(align(64)) u8 ram[8192];
static void bench(int fast,int rounds){
    Machine *m=&machine;
    X64Cpu *c=&m->cpu;
    x64_init(c);c->context=m;c->map=w_mapped;
    m->ram=ram;m->host=(u64)ram-ARENA64;m->d.brk=ARENA64+sizeof ram;
    for(u32 j=0;j<sizeof ram;j++) ram[j]=(u8)(j*31u+123u);
    for(int i=0;i<8;i++) for(int j=0;j<16;j++) c->ymm[i].d[j]=0x3f000000u+1234u*i+j;
    c->rbx=ARENA64+2048;c->rcx=256;
    PUT(c->rbx,8,c->rbx+64);PUT(c->rbx+80,8,DX12PROC+16);
    LARGE_INTEGER hz,t0,t1;
    QueryPerformanceFrequency(&hz);QueryPerformanceCounter(&t0);
    for(int i=0;i<rounds;i++){
        c->rdx=ARENA64+512*(i&3);c->rsp=ARENA64+4096;c->rip=0x1000;
        if(fast) x64_1000(c);else plain(c);
        assert(!c->trap && c->rip==DX12PROC+16 && c->rsp==ARENA64+4088);
    }
    QueryPerformanceCounter(&t1);
    if(fast && rounds>256) printf("%.9f\n",(double)(t1.QuadPart-t0.QuadPart)/(double)hz.QuadPart);
    FILE *f=NULL;
    assert(!fopen_s(&f,fast?"render.bin":"plain.bin","wb"));
    assert(fwrite(c,offsetof(X64Cpu,context),1,f)==1 && fwrite(ram,sizeof ram,1,f)==1);
    fclose(f);
}
int main(void){
    bench(0,256);bench(1,256);
    assert(!rename("render.bin","check.bin"));
    bench(1,2000000);return 0;
}
"""


def test_render_loop(tmp_path):
    guest=block(RAW)
    _,body=next(chunks(guest,static=lambda *_:None,effects={}))
    plain=translate(guest,threaded=True,cache=False).replace('x64_1000','plain')
    source=tmp_path/'render.c'
    source.write_text('\n'.join([f'#include "{(CORE/"w64.h").as_posix()}"',
                                 DRIVER.split('static u64 rng')[0],plain,*body,RUN]))
    sums=set()
    for compiler in gate.COMPILERS:
        gate.compile_c(tmp_path,compiler,[source,*(CORE/f for f in ('machine.c','heap.c','space.c','import_log.c'))])
        timing=subprocess.check_output([tmp_path/'judge.exe'],cwd=tmp_path,text=True,timeout=30)
        check=tmp_path/'check.bin'
        assert (tmp_path/'plain.bin').read_bytes()==check.read_bytes()
        check.unlink()
        data=(tmp_path/'render.bin').read_bytes()
        print(compiler,timing.strip(),hashlib.sha256(data).hexdigest())
        sums.add(data)
    assert len(sums)==1


def test_fault_publication():
    # A taken branch skips a load and its publication. The join must still
    # expose the add's inputs and result to a fault handler at the store.
    raw='488b02 4801c1 7403 4c8b0a 4c8902 0f1002 0fc6c01b 0f114210 488b03 ff5010'
    _,body=next(chunks(block(raw),static=lambda *_:None,effects={}))
    labels={line.split(':')[0]:line for line in body if line.startswith('L')}
    for label in ('L1008','L100b'):
        assert all(f'cpu->r[{r}]=c->r[{r}];' in labels[label] for r in (0,1))
        assert 'cpu->flags=c->flags;' in labels[label]
    assert 'cpu->ymm[0].xmm=c->ymm[0].xmm;' in labels['L1015']
    assert 'cpu->r[0]=c->r[0];' in labels['L101c']
    assert 'cpu->ymm' not in labels['L101c']
    for label in ('L1000','L100e','L1019'):
        assert 'cpu->rip=' in labels[label] and '=c->' not in labels[label]
    _,body=next(chunks(block(RAW),static=lambda *_:None,effects={}))
    for r in (1,2,6):
        assert f'cpu->ymm[{r}]=c->ymm[{r}]' not in '\n'.join(body)
