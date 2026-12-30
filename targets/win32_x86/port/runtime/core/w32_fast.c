/* Cold halves of the checks in w32_fast.h.
 * Nearest existing: w32_mem.c owns page state and raises guest faults; these
 * only answer whether the fast form may go on. */
#include <windows.h>
#include "w32_fast.h"
#include "w32_loader.h"

int w_range(u32 va,u32 size,int write)
{
    u32 last=va+size-1;
    if (last<va) return 0;
    for (u32 page=va>>12;page<=last>>12;++page)
        if (!(w_access[page]&(write ? W_W1 : W_R1))) return 0;
    return 1;
}

/* Some linkers and unpackers leave a whole program's code writable. Only a
 * store aimed close to itself can change an instruction its own function is
 * about to run: those pages get 2 in w_text_page and stay precise. The search
 * knows the common stores to [n]; w_own_code stops the program on any other. */
static int store(u32 op,u32 modrm)
{
    if ((modrm&0xfe)==0xa2) return 1; /* MOV [n],EAX has no ModRM */
    if ((modrm&0xc7)!=5) return 0;
    if (op<0x40) return (op&7)==1 && op!=0x39;
    if (op==0x80 || op==0x81 || op==0x83) return modrm!=0x3d;
    return (op>=0x86 && op<=0x89) || (op&0xfe)==0xc6 || op==0xfe || op==0xff;
}

void w_own_writes(u32 va,u32 size)
{
    const u8 *p=w_ptr(va,size,0);
    for (u32 i=2;i+4<=size;++i) {
        if (!store(p[i-2],p[i-1])) continue;
        u32 to;
        memcpy(&to,p+i,4);
        to-=va;
        if (to>=size || to-i+4096>8192) continue;
        w_text_page[(va+i)>>12]=w_text_page[(va+to)>>12]=2;
        w_watch=1;
    }
}

/* Before the first write to a page of writable code: a store through a
 * register, which the search cannot see, must not hit a running function. */
void w_own_code(u32 va)
{
    if (!W_FLAT_ARENA || w_generation[va>>12] || w_text_page[va>>12]>1) return;
    u32 lo=0,hi=w_entries_count;
    while (lo<hi) {
        u32 mid=lo+(hi-lo)/2;
        if (w_entries(mid)->addr<=va) lo=mid+1; else hi=mid;
    }
    DWORD64 fn=lo ? (DWORD64)w_fast_entry(lo-1) : 0,base,frame;
    if (!fn) return;
    CONTEXT c;
    void *data;
    RtlCaptureContext(&c);
    for (u32 i=0;i<1024 && c.Rip;++i) {
        PRUNTIME_FUNCTION f=RtlLookupFunctionEntry(c.Rip,&base,NULL);
        if (f && base+f->BeginAddress==fn) w_fail("running function rewritten",va);
        if (f) RtlVirtualUnwind(UNW_FLAG_NHANDLER,base,c.Rip,f,&c,&data,&frame,NULL);
        else { c.Rip=*(DWORD64 *)c.Rsp; c.Rsp+=8; }
    }
}

int w_stale(XbCpu *c,u32 segments,u32 first,u32 last)
{
    if (w_trace_calls || (c->seg_null&segments)) return 1;
    int changed=0;
    for (u32 page=first>>12;page<=last>>12;++page) {
        /* A function that can overwrite its own next instruction needs
         * per-instruction decoding even before its first guarded store. */
        if (W_FLAT_ARENA && (page>=W_PAGES ||
            ((w_prot[page]&0xcc) && (w_text_page[page]>1 || w_generation[page])))) return 1;
        changed|=w_generation[page]!=0;
    }
    for (u32 at=first;changed && at<=last;at+=8)
        if (w_diff(at,last-at<7 ? last-at+1 : 8)) return 1;
    return 0;
}

int w_movs(u32 to,u32 from,u32 count,u32 size,u32 down)
{
    if (down || count>0x10000000u/size) return 0;
    u32 bytes=count*size;
    if (to-from<bytes || !w_range(from,bytes,0) || !w_range(to,bytes,1)) return 0;
    memmove(w_ram+to,w_ram+from,bytes);
    return 1;
}

int w_stos(u32 to,u32 value,u32 count,u32 size,u32 down)
{
    if (down || count>0x10000000u/size || !w_range(to,count*size,1)) return 0;
    u8 *p=w_ram+to;
    if (size==1 || value==(value&255)*0x01010101u) memset(p,(int)(value&255),count*size);
    else if (size==4) for (u32 i=0;i<count;++i) w_put32(p+4*i,value);
    else for (u32 i=0;i<count;++i) w_put16(p+2*i,value);
    return 1;
}
