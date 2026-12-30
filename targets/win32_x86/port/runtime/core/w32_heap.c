#include "w32_history.h"

/* Metadata never aliases guest data. Dead blocks are shared between CRTs,
 * but a live block must be released through its original heap. */
enum { GLOBAL=1, HEAPS=64 };
typedef struct { u32 id,limit,used; } Heap;
typedef struct { u32 va,size,capacity,owner,locks,handle,left,right; } Block;
static Heap heaps[HEAPS];
static Block *blocks;
static u32 serial,used,reserved,free_root,process;

void w_state_heap(Snapshot *s)
{
    SAVE(process); SAVE(heaps); SAVE(serial); SAVE(used); SAVE(free_root);
    if (used) w_bytes(s,blocks,used*sizeof *blocks);
}

/* Blocks come from the monotone guest arena. Recycling never changes
 * their addresses. Movable global handles have a separate namespace. */
static Block *find(u32 id,u32 owner)
{
    if (id>=0x71000000u) {
        for (u32 i=0;i<used;++i)
            if (blocks[i].owner==owner && id==blocks[i].handle) return blocks+i;
        return NULL;
    }
    u32 lo=0,hi=used;
    while (lo<hi) {
        u32 mid=lo+(hi-lo)/2;
        if (blocks[mid].va<id) lo=mid+1;
        else hi=mid;
    }
    if (lo<used && blocks[lo].owner==owner && id==blocks[lo].handle) return blocks+lo;
    return NULL;
}

/* Free blocks form a treap ordered by capacity, then address. Links are
 * one-based indices. The priority is a fixed hash, so the shape and every
 * later choice replay exactly. */
#define NODE(i) blocks[(i)-1]
static u32 rank(u32 i) { return i*2654435761u; }
static int before(u32 a,u32 b)
{
    u32 x=NODE(a).capacity,y=NODE(b).capacity;
    return x!=y ? x<y : a<b;
}

static void recycle(Block *b)
{
    u32 n=(u32)(b-blocks)+1,*link=&free_root;
    b->owner=0;
    while (*link && rank(*link)>rank(n)) link=before(n,*link) ? &NODE(*link).left : &NODE(*link).right;
    u32 t=*link,*l=&b->left,*r=&b->right;
    *link=n;
    while (t) {
        if (before(t,n)) { *l=t; l=&NODE(t).right; t=*l; }
        else { *r=t; r=&NODE(t).left; t=*r; }
    }
    *l=*r=0;
}

/* Best fit, lowest address among equals. Blocks are never split, so a small
 * request leaves a large block alone while the arena has fresh room. */
static Block *reuse(u32 size,int any)
{
    u32 *best=NULL;
    for (u32 *link=&free_root;*link;) {
        Block *p=&NODE(*link);
        if (p->capacity>=size) { best=link; link=&p->left; }
        else link=&p->right;
    }
    if (!best) return NULL;
    Block *b=&NODE(*best);
    if (!any && b->capacity>65536 && b->capacity/4>size) return NULL;
    u32 x=b->left,y=b->right;
    while (x && y) {
        if (rank(x)>rank(y)) { *best=x; best=&NODE(x).right; x=*best; }
        else { *best=y; best=&NODE(y).left; y=*best; }
    }
    *best=x ? x : y;
    return b;
}

static u32 allocate(u32 owner,u32 size,int zero,int movable)
{
    if (size>0xfffff00) return w_error(8);
    u32 cap=size ? (size+15)&~15u : 16,va=0;
    Block *b=reuse(size,0);
    if (!b && (va=w_try_alloc(cap))==0) b=reuse(size,1);
    if (!b) {
        if (!va) return w_error(8);
        if (used==reserved) {
            /* Each entry represents at least 16 bytes of the heap range. */
            u32 count=reserved ? 2*reserved : 1024;
            Block *larger=realloc(blocks,sizeof *blocks*count);
            if (!larger) return w_error(8);
            blocks=larger; reserved=count;
        }
        b=blocks+used++;
        b->va=va; b->capacity=cap;
    }
    b->size=size; b->owner=owner; b->locks=b->left=b->right=0;
    b->handle=movable ? 0x71000000u+(++serial) : b->va;
    if (zero && size) memset(w_ptr(b->va,size,1),0,size);
    return b->handle;
}

u32 w_heap(WApi api,const u32 *a)
{
    if (api==A_LocalLock) api=A_GlobalLock;
    if (api==A_LocalUnlock) api=A_GlobalUnlock;
    if (api==A_LocalReAlloc) api=A_GlobalReAlloc;
    if (api==A_GlobalHandle || api==A_GlobalSize || api==A_GlobalFlags) {
        for (u32 i=0;i<used;++i) {
            Block *b=blocks+i;
            if (b->owner!=GLOBAL || (a[0]!=b->handle && a[0]!=b->va)) continue;
            return api==A_GlobalHandle ? b->handle : api==A_GlobalSize ? b->size : b->locks&255;
        }
        w_error(6); return api==A_GlobalFlags ? 0x8000 : 0;
    }
    if (api==A_GetProcessHeaps) {
        w_heap(A_GetProcessHeap,a);
        u32 count=0;
        for (u32 i=0;i<HEAPS;++i) if (heaps[i].id) {
            if (count<a[0]) wr32(a[1]+4*count,heaps[i].id);
            ++count;
        }
        return count;
    }
    if (api==A_GetProcessHeap) {
        u32 args[]={0,0,0};
        if (!process) process=w_heap(A_HeapCreate,args);
        return process;
    }
    if (api==A_GlobalReAlloc) {
        Block *b=find(a[0],GLOBAL);
        if (!b || b->locks) return w_error(6);
        u32 index=(u32)(b-blocks);
        u32 id=allocate(GLOBAL,a[1],!!(a[2]&64),b->handle!=b->va);
        if (!id) return 0;
        b=blocks+index;
        Block *to=find(id,GLOBAL);
        u32 n=b->size<a[1] ? b->size : a[1];
        if (n) memcpy(w_ptr(to->va,n,1),w_ptr(b->va,n,0),n);
        recycle(b); return id;
    }
    if (api==A_GlobalAlloc) return allocate(GLOBAL,a[1],!!(a[0]&64),!!(a[0]&2));
    if (api==A_GlobalFree || api==A_GlobalLock || api==A_GlobalUnlock) {
        Block *b=find(a[0],GLOBAL);
        if (!b) { w_error(6); return api==A_GlobalFree ? a[0] : 0; }
        if (api==A_GlobalFree) { recycle(b); return 0; }
        if (api==A_GlobalLock) { if (b->handle!=b->va) ++b->locks; return b->va; }
        if (b->handle==b->va) return 1;
        if (!b->locks) return w_error(158);
        return --b->locks ? 1 : w_error(0);
    }
    if (api==A_HeapCreate) {
        if (a[2] && a[1]>a[2]) return w_error(87);
        for (u32 i=0;i<HEAPS;++i) if (!heaps[i].id) {
            heaps[i]=(Heap){0x72000000u+(++serial),a[2],0};
            return heaps[i].id;
        }
        return w_error(8);
    }
    Heap *h=NULL;
    for (u32 i=0;i<HEAPS;++i) if (a[0] && heaps[i].id==a[0]) h=heaps+i;
    if (!h) return w_error(6);
    if (api==A_HeapLock || api==A_HeapUnlock) return 1; /* cooperative, atomic heap calls */
    if (api==A_HeapCompact) {
        u32 n=0;
        for (u32 i=0;i<used;++i) if (!blocks[i].owner && blocks[i].capacity>n) n=blocks[i].capacity;
        return h->limit && n>h->limit-h->used ? h->limit-h->used : n;
    }
    if (api==A_HeapWalk) {
        u32 p=a[1],last=rd32(p);
        for (u32 i=0;i<used;++i) {
            Block *b=blocks+i;
            if (b->owner!=h->id) continue;
            if (last) { if (last==b->va) last=0; continue; }
            memset(w_ptr(p,28,1),0,28); wr32(p,b->va); wr32(p+4,b->size); wr16(p+10,4);
            return 1;
        }
        return w_error(259);
    }
    if (api==A_HeapSize) {
        Block *b=find(a[2],h->id);
        return b ? b->size : UINT32_MAX;
    }
    if (api==A_HeapValidate) return !a[2] || find(a[2],h->id)!=NULL;
    if (api==A_HeapDestroy) {
        for (u32 i=0;i<used;++i) if (blocks[i].owner==h->id) recycle(blocks+i);
        h->id=0; return 1;
    }
    Block *old=NULL;
    if (api!=A_HeapAlloc) {
        old=find(a[2],h->id);
        if (!old) return w_error(87);
        if (api==A_HeapFree) { recycle(old); h->used-=old->size; return 1; }
    }
    u32 size=old ? a[3] : a[2],before=old ? old->size : 0;
    if (h->limit && size>h->limit-h->used+before) return w_error(8);
    if (old && size<=old->capacity) {
        if ((a[1]&8) && size>before) memset(w_ptr(old->va+before,size-before,1),0,size-before);
        h->used=h->used-before+size; old->size=size; return old->va;
    }
    if (old && (a[1]&16)) return w_error(8);
    u32 index=old ? (u32)(old-blocks) : UINT32_MAX;
    u32 addr=allocate(h->id,size,!!(a[1]&8),0);
    if (!addr) return 0;
    if (index!=UINT32_MAX) {
        old=blocks+index;
        if (before) memcpy(w_ptr(addr,before,1),w_ptr(old->va,before,0),before);
        recycle(old);
    }
    h->used=h->used-before+size;
    return addr;
}
