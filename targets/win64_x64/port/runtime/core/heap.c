/* Guest heap. Sixteen-byte headers live in guest memory and the bin heads in
   Device, so a snapshot carries the whole allocator. Every block has the exact
   size of its class. A free block therefore satisfies any request in its bin. */
#include "w64.h"
#include <windows.h>

enum { SMALL=64, COMMIT=1<<20 };

/* 16-byte classes to 1 KiB, then four per power of two. */
static u32 size_class(u64 n,u64 *size)
{
    if(n<=16*SMALL){
        u32 k=n?(u32)((n+15)>>4):1;
        *size=16ull*k;
        return k-1;
    }
    unsigned long e;
    _BitScanReverse64(&e,n-1);
    u32 shift=(u32)e-2;
    u64 k=(n+(1ull<<shift)-1)>>shift;
    *size=k<<shift;
    return SMALL+4*((u32)e-10)+(u32)k-5;
}

static u64 pop(Machine *m,u32 bin)
{
    u64 a=m->d.bins[bin];
    if(a) m->d.bins[bin]=GET(a-8,8);
    return a;
}

/* During a grant each view has private bin heads. Take existing blocks
   from the shared class only on a local miss. Growth changes the memory
   map, so retry that request on the owner without having mutated it. */
static u64 recycle(Machine *m,u32 bin)
{
    WLive *l=m->live;
    SRWLOCK *lock=(SRWLOCK *)&l->bin_lock[bin];
    AcquireSRWLockExclusive(lock);
    u64 a=pop(l->owner,bin);
    ReleaseSRWLockExclusive(lock);
    return a;
}

/* All lanes have joined. Return every private chain before the owner
   handles any imports, callbacks or snapshots. Nothing persists across F6. */
void w_heap_publish(Machine *m)
{
    Machine *owner=m->live->owner;
    for(u32 bin=0;bin<BINS64;bin++){
        u64 a=m->d.bins[bin];
        if(!a) continue;
        u64 last=a,next;
        while((next=GET(last-8,8))!=0) last=next;
        PUT(last-8,8,owner->d.bins[bin]);
        owner->d.bins[bin]=a;
        m->d.bins[bin]=0;
    }
}

/* Extend the break. Host pages are committed ahead and hold only zeros. The
   break stays on a page boundary, because aligned vector scans legally read
   past the last block. A region reserved in between restarts the cursor. */
static u64 extend(Machine *m,u64 n)
{
    u64 page=(m->d.top+4095)&~4095ull,limit=ARENA64+m->capacity;
    u64 a=(page==m->d.brk?m->d.top:m->d.brk)+16;
    if(n>m->capacity || a+n>limit) return 0;
    if(a+n>m->committed){
        u64 first=(m->d.brk+4095)&~4095ull,end=(a+n+COMMIT-1)&~(u64)(COMMIT-1);
        if(first<m->committed) first=m->committed;
        if(end>limit) end=limit;
        if(!VirtualAlloc(m->ram+(first-ARENA64),end-first,MEM_COMMIT,PAGE_READWRITE)) return 0;
        m->committed=end;
    }
    m->d.top=a+n;
    m->d.brk=(a+n+4095)&~4095ull;
    PUT(a-16,8,n);
    return a;
}

u64 w_alloc(Machine *m,u64 n)
{
    if(n>m->capacity) return 0;
    u64 size;
    u32 bin=size_class(n,&size);
    u64 a=pop(m,bin);
    if(m->pending_fault && !a){
        a=recycle(m,bin);
        if(!a) return 0;
    }
    /* Large requests may reuse a block of up to twice their size. */
    if(!a && size>=65536) for(u32 j=1;j<4 && !a && bin+j<BINS64;j++) a=pop(m,bin+j);
    int fresh=!a;
    if(fresh) a=extend(m,size);
    if(!a) for(u32 j=bin+1;j<BINS64 && !a;j++){fresh=0;a=pop(m,j);}
    if(!a) return 0;
#if defined(W64_PROCESS_INFO) || defined(W64_UCRT)
    /* The next-free field is unused while live. Distinguish busy entries
       from a free-list tail during a guest HeapWalk. */
    PUT(a-8,8,BAD64);
#endif
    if(fresh && size>=8192) size=(0-a)&4095; /* Whole new pages are already zero. */
    memset(M(a,size),0,(size_t)size);
    return a;
}

void w_free(Machine *m,u64 a)
{
    if(!a) return;
    if(a<HEAP64+16 || a>=m->d.brk || (a&15)) abort();
    u64 size;
    u32 bin=size_class(GET(a-16,8),&size);
    PUT(a-8,8,m->d.bins[bin]);
    m->d.bins[bin]=a;
}

/* HeapAlloc exposes the exact logical size. The high bit distinguishes
   it from a free-list link. The allocator still owns the full class. */
#define HEAP_BUSY (1ull<<63)
u64 w_heap_alloc(Machine *m,u64 n)
{
    u64 a=w_alloc(m,n);
    if(a) PUT(a-8,8,HEAP_BUSY|n);
    return a;
}
u64 w_heap_size(Machine *m,u64 a)
{
    if(a<HEAP64+16 || a>=m->d.brk || (a&15) || !w_try_ptr(m,a-16,16,0)) return BAD64;
    u64 length=GET(a-8,8)^HEAP_BUSY;
    return length<=GET(a-16,8) && length<=m->d.brk-a?length:BAD64;
}
u64 w_heap_resize(Machine *m,u64 a,u64 n,u32 flags)
{
    u64 old=w_heap_size(m,a);
    if(old==BAD64) return 0;
    if(n>GET(a-16,8)){
        if(flags&HEAP_REALLOC_IN_PLACE_ONLY) return 0;
        u64 dest=w_heap_alloc(m,n);
        if(!dest) return 0;
        memcpy(M(dest,old),R(a,old),old);
        w_free(m,a);a=dest;
    }
    if((flags&HEAP_ZERO_MEMORY) && n>old) memset(M(a+old,n-old),0,n-old);
    PUT(a-8,8,HEAP_BUSY|n);
    return a;
}

/* A block grows in place up to the size of its class. */
u64 w_resize(Machine *m,u64 a,u64 n)
{
    u64 have=GET(a-16,8);
    if(n<=have && n>=have/2) return a;
    u64 next=w_alloc(m,n);
    if(!next) return 0;
    if(n>have) n=have;
    memcpy(M(next,n),R(a,n),(size_t)n);
    w_free(m,a);
    return next;
}

u64 w_copy(Machine *m,const void *p,u64 n)
{
    u64 a=w_alloc(m,n);
    if(a) memcpy(M(a,n),p,(size_t)n);
    return a;
}
