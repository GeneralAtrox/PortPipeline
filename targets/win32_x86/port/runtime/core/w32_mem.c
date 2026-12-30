#define W32_MEM_ABI
#include "w32_history.h"
#include "w32_loader.h"
#include "w32_packs.h"
/* Host reservation is non-executable. PE VAs index this byte array.
 * Low 512 MiB for images, 256 MiB internal heap/stacks, then virtual memory.
 * A heap that fills its own range goes on in virtual memory. */
#include <windows.h>
#include "w32_fast.h"
#define LIMIT W_LIMIT
#define VM 0x30000000u
#define PAGE 4096u
#define W_GUARDED_CODE PAGE_READONLY
u32 w_generation[W_PAGES+1],w_changed;
volatile u32 w_code_gen;
u64 w_ic_epoch; /* Host-only. F6 can restore a previously used code generation. */
u8 w_dirty[W_PAGES],w_lazy[W_PAGES];
static u8 images[W_PAGES];

u8 *w_ram,w_prot[LIMIT/PAGE],w_text_page[LIMIT/PAGE];
u8 w_access[1<<20];
volatile u32 w_watch;
static u32 allocation[LIMIT/PAGE], heap = 0x20000000u, heap_end = VM;

/* Every change to w_prot or w_text_page ends here. The page before the
 * range also answers for its successor. */
static void access_pages(u32 first,u32 count)
{
    w_page_change(first,count,0);
    for (u32 i=first;i<first+count;++i)
        w_access[i]=(u8)((w_prot[i]&0xee ? W_R1 : 0) | (w_prot[i]&0xcc && !w_text_page[i] ? W_W1 : 0));
    for (u32 i=first ? first-1 : 0;i<first+count;++i) {
        u32 both=w_access[i]&w_access[i+1]&(W_R1|W_W1);
        w_access[i]=(u8)((w_access[i]&(W_R1|W_W1))|both<<2);
    }
}

static void code_changed(u32 page,u32 va)
{
    if (!++w_generation[page]) w_fail("code generation overflow",va);
    w_page_change(page,1,0);
    ++w_code_gen;
    w_dirty[page]=1;
    w_changed=w_watch=1;
}

/* Host pages never execute. A guest-writable code page starts read-only
 * so the first store invalidates translations before the CPU retries it. */
static DWORD protection(u32 page)
{
    if (!(w_prot[page]&0xee)) return PAGE_NOACCESS;
    if (!(w_prot[page]&0xcc)) return PAGE_READONLY;
    return w_text_page[page] ? W_GUARDED_CODE : PAGE_READWRITE;
}

static void protect_pages(u32 page,u32 n)
{
    DWORD old;
    for (u32 i=page;i<page+n;) {
        u32 start=i++;
        DWORD kind=protection(start);
        while (i<page+n && protection(i)==kind) ++i;
        if (!VirtualProtect(w_ram+start*PAGE,(i-start)*PAGE,kind,&old)) w_fail("host protection",start*PAGE);
    }
}

int w_guard_write(u32 page)
{
    DWORD old;
    if (page>=W_PAGES || !w_text_page[page] || !(w_prot[page]&0xcc)) return 0;
    if (!VirtualProtect(w_ram+page*PAGE,PAGE,PAGE_READWRITE,&old)) return 0;
    code_changed(page,page*PAGE);
    return 1;
}

void w_memory(void)
{
    w_ram = VirtualAlloc(NULL, W_ARENA_BYTES, MEM_RESERVE | MEM_WRITE_WATCH, PAGE_NOACCESS);
    if (!w_ram) w_fail("host reservation", LIMIT);
    w_veh_install();
    /* Delayed high-base DLLs own their slots even before first use. */
    for (u32 i=0;i<w_module_count;++i) {
        const WModule *m=w_modules+i;
        if (m->base>=LIMIT || m->size>LIMIT-m->base) w_fail("image reservation",m->base);
        if (m->base>=VM) memset(images+m->base/PAGE,1,(m->size+PAGE-1)/PAGE);
    }
    /* First heap allocation for MSVCRT variables, exit list and clock.
     * w_platform_init fills the version fields after image setup. */
    u32 crt=w_alloc(64);
    if (crt!=0x20000000u) w_fail("CRT storage",crt);
    w_watch = w_trace_calls!=0;
}

void w_map(u32 va, u32 size, u32 protect, int code)
{
    if (!size || va < 65536 || va >= LIMIT || size > LIMIT-va ||
        !VirtualAlloc(w_ram+va, size, MEM_COMMIT, PAGE_READWRITE)) w_fail("map", va);
    for (u32 i = va/PAGE; i <= (va+size-1)/PAGE; ++i) {
        w_prot[i] = (u8)protect;
        if (code) w_text_page[i] = 1;
    }
    u32 n=(va+size-1)/PAGE-va/PAGE+1;
    access_pages(va/PAGE,n);
    if (protect!=PAGE_READWRITE || code || va>=VM) protect_pages(va/PAGE,n);
}

void w_view_reserve(u32 va,u32 size)
{
    u32 n=(size+PAGE-1)/PAGE;
    memset(w_lazy+va/PAGE,1,n);
    memset(w_prot+va/PAGE,PAGE_READONLY,n);
    access_pages(va/PAGE,n);
}

void w_unmap(u32 va,u32 size)
{
    if (!VirtualFree(w_ram+va,size,MEM_DECOMMIT)) w_fail("unmap",va);
    u32 pages=(size+PAGE-1)/PAGE;
    ++w_ic_epoch;
    w_page_change(va/PAGE,pages,1);
    memset(w_prot+va/PAGE,0,pages);
    memset(w_text_page+va/PAGE,0,pages);
    memset(w_dirty+va/PAGE,0,pages);
    memset(w_lazy+va/PAGE,0,pages);
    memset(w_generation+va/PAGE,0,pages*sizeof(u32));
    access_pages(va/PAGE,pages);
}

int w_code_page(u32 addr)
{
    return addr<LIMIT && w_text_page[addr/PAGE] && (w_prot[addr/PAGE]&0xee);
}

u8 *w_span(u32 va, u32 size, int write)
{
    if (!size || va >= LIMIT || size > LIMIT-va) return NULL;
    for (u32 i = va/PAGE; i <= (va+size-1)/PAGE; ++i) {
        if (!(w_prot[i] & (write ? 0xcc : 0xee))) return NULL;
    }
    if (write) {
        for (u32 i=va/PAGE;i<=(va+size-1)/PAGE;++i) if (w_text_page[i]) {
            w_own_code(va);
            if (!w_guard_write(i)) w_fail("code protection",va);
        }
    }
    return w_ram+va;
}

u8 *w_ptr(u32 va, u32 size, int write)
{
    u8 *p = w_span(va, size, write);
    if (!p && size && w_thread->fault_pc && !w_thread->seh_busy) {
        w_access_fault(va,write);
        p=w_span(va,size,write); /* continue execution retries the exact access */
    }
    if (!p && write && va<LIMIT && w_text_page[va/PAGE]) w_fail("guest code write",va);
    if (!p) w_fail(write ? "write fault" : "read fault", va);
    return p;
}

/* Single-page data access. Keep split accesses, faults and code writes on
 * the full span path so retries and instruction invalidation stay exact. */
static __forceinline u8 *scalar(u32 a,u32 n,int write)
{
    u8 *p=w_direct(a,n,write);
    return p ? p : w_ptr(a,n,write);
}

u32 rd8(u32 a) { return *scalar(a,1,0); }
u32 rd16(u32 a) { u16 v; memcpy(&v,scalar(a,2,0),2); return v; }
u32 rd32(u32 a) { u32 v; memcpy(&v,scalar(a,4,0),4); return v; }
void wr8(u32 a,u32 v) { *scalar(a,1,1) = (u8)v; }
void wr16(u32 a,u32 v) { u16 x = (u16)v; memcpy(scalar(a,2,1),&x,2); }
void wr32(u32 a,u32 v) { memcpy(scalar(a,4,1),&v,4); }

/* The first free run of pages at or above p, on a 64 KiB boundary. */
static u32 vacant(u32 p,u32 pages,u32 end)
{
    for (;p+pages<=end;p+=16) {
        u32 i=0;
        while (i<pages && !allocation[p+i] && !images[p+i]) ++i;
        if (i==pages) return p;
        p += i & ~15u;
    }
    return 0;
}

static void claim(u32 p,u32 pages)
{
    for (u32 i=0;i<pages;++i) allocation[p+i]=p*PAGE;
    w_page_change(p,pages,0);
}

/* Heap addresses only ever rise, so the block table stays sorted. The end
 * stays below the handle ranges, which begin at 0x71000000. */
static int heap_grow(u32 size)
{
    u32 pages=((size>0x1000000u ? size : 0x1000000u)+0xffffu)/0x10000u*16;
    u32 p=vacant(heap_end/PAGE,pages,W_HEAP_LIMIT/PAGE);
    if (!p) return 0;
    claim(p,pages);
    if (p*PAGE!=heap_end) heap=p*PAGE;
    heap_end=(p+pages)*PAGE;
    return 1;
}

u32 w_try_alloc(u32 size)
{
    if (!size || size>0x10000000u || (size>heap_end-heap && !heap_grow(size))) return 0;
    u32 va = heap;
    heap += (size+15u)&~15u;
    w_map(va, size, PAGE_READWRITE, 0);
    return va;
}

u32 w_alloc(u32 size)
{
    u32 va=w_try_alloc(size);
    if (!va) w_fail("guest heap exhausted",size);
    return va;
}

const char *w_str(u32 va)
{
    for (u32 n=0; n<65536; ++n)
        if (!rd8(va+n)) return (const char *)w_ptr(va,n+1,0);
    w_fail("unterminated string",va);
}

u32 w_string(const char *s)
{
    u32 size = (u32)strlen(s)+1, va = w_alloc(size);
    memcpy(w_ptr(va,size,1),s,size);
    return va;
}

u32 w_virtual(WApi api, const u32 *a)
{
    u32 va = a[0], size = a[1], kind = a[2], p = va/PAGE;
    if (api==A_VirtualQuery) {
        if (kind<28 || va>=LIMIT) return w_error(87);
        u32 first=p,end=p+1;
        while (end<LIMIT/PAGE && w_prot[end]==w_prot[p] && allocation[end]==allocation[p]) ++end;
        u32 image=w_owner(va);
        if (w_prot[p] && !allocation[p])
            while (first && w_prot[first-1]==w_prot[p] && !allocation[first-1]) --first;
        u32 base=allocation[p] ? allocation[p] : image<32 ? w_modules[image].base : w_prot[p] ? first*PAGE : 0;
        u32 state=w_prot[p] ? MEM_COMMIT : allocation[p] ? MEM_RESERVE : MEM_FREE;
        u32 info[]={p*PAGE,base,w_prot[p],(end-p)*PAGE,state,w_prot[p],
            state==MEM_FREE ? 0u : image<32 ? MEM_IMAGE : MEM_PRIVATE};
        memcpy(w_ptr(size,28,1),info,28); return 28;
    }
    if (va >= LIMIT || size > LIMIT-va) return w_error(487);
    if (api == A_VirtualFree && kind == MEM_RELEASE) {
        if (w_lazy[p]) return w_error(487);
        if (size || !va || va%PAGE || allocation[p]!=va) return w_error(87);
        u32 start=p;
        while (p < LIMIT/PAGE && allocation[p]==va) allocation[p++]=0;
        w_unmap(va,(p-start)*PAGE);
        return 1;
    }
    if (!size) return w_error(87);
    u32 pages = (va%PAGE+size+PAGE-1)/PAGE;
    if (api==A_VirtualAlloc && (!(kind&(MEM_RESERVE|MEM_COMMIT)) ||
        !a[3] || a[3]>128 || (a[3]&(a[3]-1)))) return w_error(87);
    if (api == A_VirtualProtect) {
        if (kind > 128 || !kind || (kind & (kind-1))) return w_error(87);
        for (u32 i=0;i<pages;++i) if (!w_prot[p+i] || w_lazy[p+i]) return w_error(487);
        wr32(a[3],w_prot[p]);
        memset(w_prot+p,(int)kind,pages);
        for (u32 i=p;i<p+pages;++i) if (w_text_page[i]) {
            if (!(kind&0xee) || (!W_FLAT_ARENA && (kind&0xcc))) code_changed(i,va);
            else if (kind&0xcc) { w_text_page[i]=2; w_watch=1; }
        }
        protect_pages(p,pages);
        access_pages(p,pages);
        return 1;
    }
    if (api == A_VirtualAlloc && (!va || (kind & MEM_RESERVE))) {
        if (!va) {
            p=vacant(VM/PAGE,pages,LIMIT/PAGE);
            if (!p) return w_error(8);
        }
        if (p<VM/PAGE || p%16) return w_error(487);
        for (u32 i=0;i<pages;++i) if (allocation[p+i] || images[p+i]) return w_error(487);
        claim(p,pages);
    }
    for (u32 i=0;i<pages;++i)
        if (w_lazy[p+i] || !allocation[p] || allocation[p+i]!=allocation[p]) return w_error(487);
    if (api==A_VirtualFree) {
        if (kind!=MEM_DECOMMIT) return w_error(87);
        w_unmap(p*PAGE,pages*PAGE);
        return 1;
    }
    if (kind & MEM_COMMIT) w_map(p*PAGE,pages*PAGE,a[3],0);
    return p*PAGE;
}

void w_state_mem(Snapshot *s)
{
    /* Keep the reservation stable for pointers held by parked callers. */
    if (s->load && !VirtualFree(w_ram,LIMIT,MEM_DECOMMIT)) w_fail("reset RAM",0);
    SAVE(heap); SAVE(heap_end);
    u32 generation=w_code_gen,watch=w_watch;
    SAVE(watch);
    SAVE(w_changed); SAVE(generation);
    if (s->load) { w_code_gen=generation; ++w_ic_epoch; }
    if (s->pages) {
        w_pages_state(s->pages,s->load,allocation);
        if (s->load) {
            access_pages(0,W_PAGES);
            w_watch=watch || w_trace_calls;
            for (u32 i=0;i<W_PAGES;) {
                if (!w_prot[i] || w_lazy[i]) { ++i; continue; }
                u32 start=i++;
                while (i<W_PAGES && w_prot[i] && !w_lazy[i]) ++i;
                protect_pages(start,i-start);
            }
            w_page_change(0,0,0);
        }
        return;
    }
    SAVE(w_prot);
    SAVE(w_text_page);
    SAVE(allocation);
    SAVE(w_generation);
    SAVE(w_lazy); SAVE(w_dirty);
    if (s->load) {
        access_pages(0,LIMIT/PAGE);
        w_watch=watch || w_trace_calls;
    }
    for (u32 i=0;i<LIMIT/PAGE;) {
        if (!w_prot[i] || w_lazy[i]) { ++i; continue; }
        u32 start=i++;
        while (i<LIMIT/PAGE && w_prot[i] && !w_lazy[i] && (w_prot[i]&0xee)==(w_prot[start]&0xee)) ++i;
        u32 size=(i-start)*PAGE;
        u8 *ptr=w_ram+start*PAGE;
        if (s->load && !VirtualAlloc(ptr,size,MEM_COMMIT,PAGE_READWRITE)) w_fail("restore pages",start);
        DWORD old;
        int hidden=!(w_prot[start]&0xee);
        if (!s->load && hidden && !VirtualProtect(ptr,size,PAGE_READONLY,&old)) w_fail("snapshot protection",start);
        w_bytes(s,ptr,size);
        if (s->load || hidden) protect_pages(start,i-start);
    }
}
