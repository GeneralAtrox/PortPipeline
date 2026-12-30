"""A guest loop that waits for another thread must hand the turn back."""
from pathlib import Path
from struct import pack_into
import hashlib
import subprocess
import sys

from iced_x86 import Decoder
import pytest

TARGET = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TARGET),str(TARGET/'port/tools'),str(TARGET/'tests')]
from test_pe64 import fixture, OPT
from test_w64_port import compiled, gate
from gen_win64_x64 import generate
from x64.spin import spins


def found(text):
    code = {i.ip:i for i in Decoder(64,bytes.fromhex(text),ip=0x1000)}
    return {pc-0x1000 for pc in spins(code)}


@pytest.mark.parametrize('text,at', [
    ('8b01 a801 75fa c3', 4),              # mov eax,[rcx] / test al,1 / jne
    ('89c2 8611 84d2 75f8 c3', 6),         # mov edx,eax / xchg [rcx],dl / test / jne
    ('f390 8b01 85c0 75f8 c3', 6),         # pause in the loop
    ('f390 ffca 75fa c3', 4),              # a counted back-off is still a wait
    ('eb02 f390 8b01 85c0 75f8 c3', 8),    # entered at its test
    ('833900 7402 ebf9 c3', 5),            # cmp [rcx],0 / je out / jmp
])
def test_waits(text, at):
    assert found(text) == {at}


@pytest.mark.parametrize('text', [
    'ffc9 75fc c3',                        # counter
    '488b09 4885c9 75f8 c3',               # list walk
    '8b01 48ffc1 85c0 75f7 c3',            # string scan
    '8b01 890a a801 75f8 c3',              # stores of its own
    'ff09 75fc c3',                        # counter in memory
    '8d5001 f00fb111 75f7 c3',             # compare-exchange retry carries EAX
    'd9f8 9bdfe0 9e 7af8 c3',              # fprem works on ST0
    'e8fbffffff 85c0 75f7 c3',             # a call already ends the part
    '7402 eb02 ebfc c3',                   # backward jump outside any loop
])
def test_work(text):
    assert not found(text)


HARNESS = r'''
#include <assert.h>
#include "w64.h"
#include <windows.h>
static Machine state;
static u64 forbidden_size(Machine *m){(void)m;abort();}
static int forbidden_gpu(Machine *m){(void)m;abort();}

static void hot_slots(Machine *m,u64 other)
{
    static const WImport imports[]={
        {0,"TlsGetValue",NULL},{0,"TlsSetValue",NULL},
        {0,"FlsGetValue",NULL},{0,"FlsSetValue",NULL}
    };
    u64 teb=m->cpu.gs_base;
    for(int i=0;i<4;i+=2){
        Service get=w_hot(imports+i),set=w_hot(imports+i+1);
        m->cpu.rcx=0;
        u64 key=w_local(m,i?"FlsAlloc":"TlsAlloc");
        assert(key && key<64 && get && set);
        m->cpu.rcx=key;m->cpu.rdx=0xfeed123456789abcull;
        PUT(m->d.scratch+48,4,17);
        assert(set(m,imports[i+1].name) && GET(m->d.scratch+48,4)==17);
        m->cpu.gs_base=other;
        assert(!get(m,imports[i].name) && !GET(m->d.scratch+48,4));
        m->cpu.gs_base=teb;
        assert(get(m,imports[i].name)==m->cpu.rdx);
        assert(w_local(m,i?"FlsFree":"TlsFree"));
        assert(!get(m,imports[i].name) && GET(m->d.scratch+48,4)==87);
        m->cpu.rcx=64;
        assert(!set(m,imports[i+1].name) && GET(m->d.scratch+48,4)==87);
    }
}

static void workers(Machine *m,u64 flag)
{
    u64 fn=program.base+0x1000;
    PUT(flag,8,0x100000001ull);
    u64 first=w_spawn(m,fn,flag),second=w_spawn(m,fn,flag+4);
    assert(first && second && w_schedule(m,17)==2);
    Worker *a=m->d.jobs,*b=a+1;
    assert(a->attached && b->attached && a->teb!=b->teb);
    a->error=71;b->error=42;
    a->wake=m->d.ms+7;
    Waiter *wait=m->d.waits+2;
    wait->key=flag+4;wait->until=BAD64;
    u32 n=w_size(m);
    u8 *stage=malloc(n),*check=malloc(n),*end=malloc(n);
    assert(stage && check && end && w_checkpoint(m,stage,0));
    memcpy(check,stage,n);
    PUT(b->teb+0x1488,8,99);
    m->gpu_size=forbidden_size;m->capture_gpu=forbidden_gpu;
    m->working=1;
    assert(!w_size(m) && !w_checkpoint(m,stage,1) && !w_restore(m,stage,n));
    m->working=0;m->callbacks=1;
    assert(!w_size(m) && !w_checkpoint(m,stage,0) && !w_restore(m,stage,n));
    m->callbacks=0;m->gpu_size=NULL;m->capture_gpu=NULL;
    assert(!memcmp(check,stage,n) && m->watch && m->watch->valid);
    m->posted=1;m->yielded=3;
    LARGE_INTEGER hz,start,stop;
    QueryPerformanceFrequency(&hz);
    u32 fast=0;
    double elapsed=0;
    for(u32 j=0;j<64;j++){
        PUT(a->teb+0x1488,8,j);
        m->cpu.r12=j;
        b->error=42+j;
        QueryPerformanceCounter(&start);
        assert(w_size(m)==n && w_checkpoint(m,stage,1));
        QueryPerformanceCounter(&stop);
        double ms=1000.0*(double)(stop.QuadPart-start.QuadPart)/(double)hz.QuadPart;
        elapsed+=ms;
        if(ms<1.0) ++fast;
    }
    fprintf(stderr,"two parked workers %.4f ms, %u/64 under 1 ms\n",elapsed/64,fast);
    assert(fast>32 && w_checkpoint(m,check,0) && !memcmp(stage,check,n));
    FILE *f=fopen("workers.bin","wb");
    assert(f && fwrite(stage,1,n,f)==n && !fclose(f));
    for(int i=0;i<4;i++){
        if(i) assert(w_restore(m,stage,n));
        assert(m->posted==1 && m->yielded==3);
        m->posted=m->yielded=0;
        assert(a->error==71 && b->error==105 && m->cpu.r12==63);
        assert(GET(a->teb+0x1488,8)==63 && GET(b->teb+0x1488,8)==99);
        PUT(flag,8,0);
        w_schedule(m,8);
        assert(!GET(first,4) && !GET(second,4));
        wait->signaled=1;
        w_schedule(m,8);
        assert(!GET(first,4) && GET(second,4) && GET(second+8,4)==42);
        m->d.ms+=7;w_schedule(m,8);
        assert(GET(first,4) && GET(first+8,4)==42 && !m->working);
        assert(w_size(m)==n && w_checkpoint(m,i?check:end,0));
        if(i) assert(!memcmp(end,check,n));
    }
    free(stage);free(check);free(end);
}
int main(void)
{
    static u8 buf[0x3000];
    Machine *m=&state;
    FILE *f=fopen("image.bin","rb");
    assert(f && fread(buf,1,sizeof buf,f)==sizeof buf);fclose(f);
    assert(w_load(m,&program,buf,program.base));
    m->cpu.rsp-=128;
    const u64 flag=ARENA64+64;
    for(u32 k=0;k<2;k++){
        const u64 fn=program.base+0x1000+0x100*k;
        /* The main thread: every turn ends on time, and the wait resumes. */
        PUT(flag,4,1);
        X64Cpu saved=m->cpu;
        xpush(&m->cpu,0,8);
        m->cpu.rcx=flag;m->cpu.rdx=1;m->cpu.rip=fn;
        for(u32 j=1;j<200;j+=37){
            u32 used=0;
            while(used<j) used+=w_advance(m,j-used);
            assert(used==j && m->cpu.rip>=fn && m->cpu.rip<fn+16);
        }
        PUT(flag,4,0);
        while(m->cpu.rip) w_advance(m,64);
        assert(m->cpu.rax==42);
        m->cpu=saved;
        /* A worker: the scheduler gets its turn back. */
        PUT(flag,4,1);
        u64 job=w_spawn(m,fn,flag);
        for(u32 j=0;j<5;j++) w_schedule(m,128);
        assert(job && !GET(job,4));
        PUT(flag,4,0);
        w_schedule(m,128);
        assert(GET(job,4) && GET(job+8,4)==42);
    }
    workers(m,flag);
    hot_slots(m,w_alloc(m,0x2000));
    puts("done");
    w_destroy(m);return 0;
}'''


@pytest.fixture(scope='module')
def worker_bytes():
    return []


@pytest.mark.parametrize('compiler',gate.COMPILERS)
def test_waiting_threads_take_turns(tmp_path,compiler,worker_bytes):
    buf = fixture()
    for i in (0,1,3,9,10,13):
        pack_into('<II',buf,OPT+112+8*i,0,0)
    done = 'b82a000000 c3'
    code = {0x1000:'8b01 a801 75fa'+done, 0x1100:'b201 8611 84d2 75f8'+done}
    for at,text in code.items():
        raw = bytes.fromhex(text)
        buf[at:at+len(raw)] = raw
    image = tmp_path/'wait.bin'
    image.write_bytes(buf)
    gen = tmp_path/'gen'
    generate(image,gen)
    (gen/'fixture.c').write_text(HARNESS)
    compiled(gen,compiler)
    run = subprocess.run([gen/'fixture.exe'],cwd=gen,capture_output=True,text=True,timeout=30)
    assert (run.returncode,run.stdout) == (0,'done\n'), run.stderr

    data = (gen/'workers.bin').read_bytes()
    print(compiler,len(data),hashlib.sha256(data).hexdigest(),run.stderr.strip())
    if not worker_bytes:
        worker_bytes.append(data)
    assert data==worker_bytes[0]
