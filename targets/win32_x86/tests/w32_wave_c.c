/* Headless synthetic guest, including real Windows faults and F6 commits. */
#include <windows.h>
#include "w32_fixture.h"
#include "w32_calls.h"
#include "w32_history.h"
#include "w32_fast.h"
#include "base.h"

LONG CALLBACK w_veh(EXCEPTION_POINTERS *e);

static MEMORY_BASIC_INFORMATION query(u32 va)
{
    MEMORY_BASIC_INFORMATION info;
    CHECK(VirtualQuery(w_ram+va,&info,sizeof info)==sizeof info);
    return info;
}

/* Keep the fault in a separate activation. clang-cl may elide the SEH
 * table around an inline store when compiling synchronous exceptions. */
static void host_store(volatile u8 *address) { *address=1; }
static void (*volatile issue_store)(volatile u8 *)=host_store;

static void guards(void)
{
    u8 *const ram=w_ram;
    EXCEPTION_RECORD r={0};
    EXCEPTION_POINTERS e={&r,NULL};
    r.ExceptionCode=EXCEPTION_ACCESS_VIOLATION;
    r.NumberParameters=2;
    r.ExceptionInformation[1]=(uintptr_t)&e;
    CHECK(w_veh(&e)==EXCEPTION_CONTINUE_SEARCH);
    r.ExceptionInformation[1]=(uintptr_t)ram+W_ARENA_BYTES;
    CHECK(w_veh(&e)==EXCEPTION_CONTINUE_SEARCH);
    r.ExceptionCode=EXCEPTION_BREAKPOINT;
    CHECK(w_veh(&e)==EXCEPTION_CONTINUE_SEARCH);
    CHECK(query(0).State==MEM_RESERVE && query(UINT32_MAX).State==MEM_RESERVE);
    MEMORY_BASIC_INFORMATION end;
    CHECK(VirtualQuery(ram+0x100000000ULL,&end,sizeof end)==sizeof end);
    CHECK(end.State==MEM_RESERVE && (u8 *)end.BaseAddress+end.RegionSize==ram+W_ARENA_BYTES);
    /* A real unrelated AV must reach host SEH unmodified. */
    volatile u8 *host=VirtualAlloc(NULL,4096,MEM_RESERVE,PAGE_NOACCESS);
    CHECK(host);
    int caught=0;
    __try { issue_store(host); }
    __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION ?
             EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) { caught=1; }
    CHECK(caught && VirtualFree((void *)host,0,MEM_RELEASE));
    u32 code=0x106000,old=w_alloc(4);
    CHECK(CALL(VirtualProtect,code,4096,PAGE_EXECUTE_READWRITE,old));
    CHECK(query(code).Protect==PAGE_READONLY);
    u32 gen=w_code_gen;
    W_WR32(code+1,19);
    CHECK(w_code_gen==gen+1 && w_dirty[code>>12] && W_RD32(code+1)==19);
    CHECK(query(code).Protect==PAGE_READWRITE);
    u32 high=CALL(VirtualAlloc,0x7c340000,65536,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
    CHECK(high==0x7c340000);
    W_WR32(high+3,0x1234);
    CHECK(W_RD32(high+3)==0x1234 && CALL(VirtualFree,high,0,MEM_RELEASE));
}

static void archive(void)
{
    u8 *const ram=w_ram;
    u32 f=CALL(CreateFileA,w_string("archive.big"),GENERIC_READ,0,0,OPEN_EXISTING,0,0);
    CHECK(f!=UINT32_MAX);
    u32 m=CALL(CreateFileMappingA,f,0,PAGE_READONLY,0,0,0);
    CHECK(m);
    u32 tape=w_journal_count(),buf=w_alloc(65540);
    u32 held=CALL(MapViewOfFile,m,FILE_MAP_READ,0,0,0x100000);
    CHECK(held && !CALL(VirtualFree,held,0,MEM_RELEASE));
    u32 tail=CALL(MapViewOfFile,m,FILE_MAP_READ,0,0x7fff0000,0);
    CHECK(tail && W_RD32(tail+65532)==0xabcdef12 && CALL(UnmapViewOfFile,tail));
    for (u32 i=0;i<192;++i) {
        u32 off=i*65536;
        u32 p=CALL(MapViewOfFile,m,FILE_MAP_READ,0,off,16u<<20);
        CHECK(p && p!=held && query(p).State==MEM_RESERVE);
        CHECK(W_RD32(p+65536)==0xcafe0001+i);
        MEMORY_BASIC_INFORMATION info=query(p+65536);
        CHECK(info.State==MEM_COMMIT && info.Protect==PAGE_READONLY && info.RegionSize==65536);
        CHECK(query(p).State==MEM_RESERVE && query(p+131072).State==MEM_RESERVE);
        void *hits[16];
        ULONG_PTR n=16;
        DWORD unit;
        CHECK(!GetWriteWatch(0,ram+p,16u<<20,hits,&n,&unit) && n==0);
        CHECK(CALL(UnmapViewOfFile,p) && query(p+65536).State==MEM_RESERVE);
        CHECK(CALL(ReadFile,f,buf,65536,buf+65536,0) && rd32(buf)==0xcafe0000+i);
        CHECK(w_journal_count()==tape);
    }
    CHECK(CALL(SetFilePointer,f,0,0,1)==192*65536);
    CHECK(CALL(CloseHandle,f) && CALL(CloseHandle,m));
    CHECK(W_RD32(held)==0xcafe0000 && CALL(UnmapViewOfFile,held));
    fprintf(stderr,"archive windows=192 journal growth=0\n");
}

static u64 ticks(void)
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (u64)now.QuadPart;
}

static void throughput(void)
{
    u8 *const ram=w_ram;
    u32 p=w_alloc(32768),slow=0,fast=0;
    for (u32 j=0;j<8192;++j) wr32(p+4*j,j);
    u64 a=ticks();
    for (u32 i=0;i<4000000;++i) slow+=rd32(p+((i*101)&32764));
    u64 b=ticks();
    for (u32 i=0;i<4000000;++i) fast+=W_RD32(p+((i*101)&32764));
    u64 d=ticks();
    CHECK(slow==fast);
    fprintf(stderr,"checked=%llu flat=%llu ticks sum=%u\n",b-a,d-b,fast);
}

static void pages(void)
{
    Snapshot states[6]={0};
    u32 p=CALL(VirtualAlloc,0,65536,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    CHECK(p);
    for (u32 i=0;i<6;++i) {
        if (i==3) {
            CHECK(CALL(VirtualFree,p,4096,MEM_DECOMMIT));
            CHECK(CALL(VirtualAlloc,p,4096,MEM_COMMIT,PAGE_READWRITE)==p);
        } else wr32(p,10+i);
        wr32(p+4096*(i+1),100+i);
        states[i].pages=w_pages_new(i ? states[i-1].pages : NULL);
        w_state_mem(states+i);
    }
    const u32 order[]={4,0,5,2,3,1,5};
    for (u32 k=0;k<7;++k) {
        u32 i=order[k];
        Snapshot *s=states+i;
        s->load=1; s->at=0;
        w_state_mem(s);
        CHECK(rd32(p)==(i==3 ? 0 : 10+i));
        for (u32 j=0;j<6;++j) CHECK(rd32(p+4096*(j+1))==(j<=i ? 100+j : 0));
    }
    for (u32 i=0;i<6;++i) { free(states[i].bytes); w_pages_drop(states[i].pages); }
    CHECK(!w_pages_bytes());
}

void xb_fn_00101000(XbCpu *c)
{
    u8 *const ram=w_ram;
    const char *fault=host_arg("--fault");
    if (fault) {
        u32 addr=!strcmp(fault,"wrap") ? 0xfffffffeu : 0;
        c->eax=W_RD32(addr);
        w_fail("unexpected read",addr);
    }
    guards();
    archive();
    throughput();
    pages();
    u32 p=w_alloc(4096);
    u32 f=CALL(CreateFileA,w_string("archive.big"),GENERIC_READ,0,0,OPEN_EXISTING,0,0);
    u32 m=CALL(CreateFileMappingA,f,0,PAGE_READONLY,0,0,0);
    u32 v=CALL(MapViewOfFile,m,FILE_MAP_READ,0,0,256*65536);
    CHECK(v && CALL(CloseHandle,f) && CALL(CloseHandle,m));
    for (u32 i=1;i<=380;++i) {
        CHECK(w_frames==i-1 && rd32(p)==i-1);
        CHECK(W_RD32(v+(i%192)*65536)==0xcafe0000+i%192);
        wr32(p,i);
        u32 pixels[]={i,i*3,i*7,0x123456};
        w_pcm_hash=w_hash(w_pcm_hash,pixels,sizeof pixels);
        w_samples+=4;
        w_present_dib(p,2,2,(const u8 *)pixels,NULL);
        w_park();
    }
    CHECK(CALL(UnmapViewOfFile,v) && rd32(p)==380 && w_samples==1520);
    fprintf(stderr,"Wave C complete pcm=%08x xrgb=%08x\n",w_pcm_hash,w_picture());
    w_abi(c,0,0);
}
