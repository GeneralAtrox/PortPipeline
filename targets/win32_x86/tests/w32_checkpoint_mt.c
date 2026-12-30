/* Wait on a real guest event and carry independent state in the guest
 * register file, guest stack, TLS, and a volatile host stack local. */
#include <windows.h>
#include "w32_fixture.h"
#include "w32_calls.h"
#include "w32_history.h"
#include "w32_threads.h"
#include "base.h"

void xb_fn_00101010(XbCpu *c)
{
    u32 p=rd32(c->esp+4),tls=rd32(p),event=rd32(p+4);
    u32 stack=c->esp-1024;
    volatile u32 local=0;
    c->edi=0;
    wr32(stack,0);
    for (;;) {
        CHECK(!w_sync(A_WaitForSingleObject,ARGS(event,INFINITE)));
        CHECK(local==rd32(p+8) && c->edi==local && rd32(stack)==local);
        CHECK(w_tls(A_TlsGetValue,&tls)==local);
        ++local;
        CHECK(w_tls(A_TlsSetValue,ARGS(tls,local)));
        c->edi=local;
        wr32(stack,local);
        wr32(p+8,local);
        wr32(p+4096*(1+local%256),local);
    }
}

void xb_fn_00101020(XbCpu *c)
{
    u32 p=rd32(c->esp+4),tls=rd32(p);
    u32 n=0;
    for (;;) {
        CHECK(w_tls(A_TlsGetValue,&tls)==n && rd32(p+12)==n);
        ++n;
        CHECK(w_tls(A_TlsSetValue,ARGS(tls,n)));
        wr32(p+12,n);
        w_yield();
    }
}

/* Make the seek decision outside the Present caller. Otherwise clang can
 * duplicate the park site on the trigger frame, forcing a safe boot replay. */
static __declspec(noinline) void queue_second(u32 i)
{
    static int rewound;
    if (!host_arg("--twice")) return;
    if (i==193 && rewound==1) {
        w_queued=65;
        rewound=2;
    }
    if (i==240 && !rewound) rewound=1;
}

void xb_fn_00101000(XbCpu *c)
{
    const char *bench=host_arg("--dirty");
    int extra=host_arg("--extra")!=NULL;
    int fenced=host_arg("--fenced")!=NULL;
    u32 pages=bench ? strtoul(bench,NULL,10) : 0;
    u32 arena=CALL(VirtualAlloc,0,384u<<20,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    u32 p=w_alloc(257*4096),event=CALL(CreateEventA,0,0,1,0);
    CHECK(arena && event && pages<=512);
    wr32(p,CALL(TlsAlloc,0)); wr32(p+4,event);
    CHECK(CALL(CreateThread,0,0,0x101010,p,0,0));
    CHECK(CALL(CreateThread,0,0,0x101020,p,0,0));
    u32 end=bench ? 60*220 : 252;
    for (u32 i=1;i<=end;++i) {
        if (extra && i==205) CHECK(CALL(CreateThread,0,0,0x101020,p,CREATE_SUSPENDED,0));
        w_yield();
        CHECK(rd32(p+8)==i && rd32(p+12)==i && rd32(p+4096*(1+i%256))==i);
        CHECK(!w_tls(A_TlsGetValue,ARGS(rd32(p))) && w_sync(A_SetEvent,&event));
        if (!bench) {
            /* Multiple sparse leaves and 64 KiB group boundaries. Check the
             * previous value on every visit, including the new branch. */
            u32 slot=arena+4096*((i%31)*3071);
            CHECK(rd32(slot)==(i>31 ? i-31 : 0));
            wr32(slot,i);
        } else if (!(i%60)) {
            for (u32 j=0;j<pages;++j) wr32(arena+4096*(j*191),i+j);
        }
        u32 pixels[]={i,rd32(p+8),rd32(p+12),rd32(arena)};
        w_pcm_hash=w_hash(w_pcm_hash,pixels,sizeof pixels);
        w_samples+=4;
        w_present_dib(p,2,2,(const u8 *)pixels,NULL);
        if (fenced && i<=60 && !w_replaying) w_io_barrier();
        if (fenced && i>60 && i<=120) threads[1].seh_busy=1;
        queue_second(i);
        w_park();
        if (fenced && i<=120) {
            CHECK(!w_pages_bytes() && !w_checkpoint_bytes());
            threads[1].seh_busy=0;
        }
    }
    fprintf(stderr,"workers complete pcm=%08x xrgb=%08x\n",w_pcm_hash,w_picture());
    w_abi(c,0,0);
}
