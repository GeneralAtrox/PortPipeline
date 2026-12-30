"""Instrument the slow mapper to check the fast path's exact acceptance domain."""
from pathlib import Path
import subprocess
import sys

TARGET = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(TARGET))
import validate as gate

SOURCE = r'''
#include "w64.h"
#include <assert.h>
static u8 slow[8],image[12288],ram[8192],dirty[2],access_bits[3]={1,3,0};
static u32 calls,io_calls;
u8 *w_mapped(X64Cpu *c,u64 a,u32 n,int wr){
    (void)c;(void)a;(void)n;(void)wr;
    ++calls;return slow;
}
static u8 *io_map(X64Cpu *c,u64 a,u32 n,int wr){++io_calls;return w_mapped(c,a,n,wr);}
int main(void){
    static Machine state;
    WProgram p={0};
    Machine *m=&state;
    X64Cpu *c=&m->cpu;
    x64_init(c);c->map=w_mapped;c->context=m;
    p.length=sizeof image;
    m->p=&p;m->base=0x140000000ull;m->image=image;m->image_access=access_bits;
    m->ram=ram;m->d.brk=ARENA64+8180;m->dirty_pages=dirty;
    u64 bases[]={m->base,ARENA64,UINT64_MAX-32};
    for(unsigned b=0;b<3;++b) for(u32 n=1;n<=8;n*=2) for(int wr=0;wr<2;++wr){
        for(u64 off=0;off<12300;++off){
            u64 a=bases[b]+off;
            int same=(a>>12)==((a+n-1)>>12);
            int allowed=b==0 ? off+n<=8192 && (!wr || off>=4096) : b==1 && off+n<=8180;
            calls=0;dirty[0]=dirty[1]=0;
            u8 *q=w_scalar(c,a,n,wr);
            if(same && allowed){
                assert(!calls && q==(b?ram:image)+off);
                assert((dirty[0]+dirty[1])==(b && wr));
                if(b && wr) assert(dirty[off>>12]);
            } else assert(calls==1 && q==slow && !dirty[0] && !dirty[1]);
        }
    }
    c->map=io_map;
    calls=0;PUT(ARENA64,8,123);assert(GET(ARENA64,8)==123 && calls==2 && io_calls==2);
    c->map=w_mapped;m->d.brk=ARENA64+4096;
    assert(w_scalar(c,ARENA64+4096,4,0)==slow);
    return 0;
}
'''


def test_checked_map(tmp_path):
    src = tmp_path/'checked.c'
    inc = TARGET/'port/runtime/core/w64.h'
    src.write_text(SOURCE.replace('"w64.h"',f'"{inc.as_posix()}"'))
    for compiler in gate.COMPILERS:
        gate.compile_c(tmp_path,compiler,[src])
        subprocess.run([tmp_path/'judge.exe'],cwd=tmp_path,check=True)
