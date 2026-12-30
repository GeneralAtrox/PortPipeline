#include "w32_packs.h"

/* IMalloc shares the guest task allocator. No host shell objects cross
 * the ABI. COM AddRef / Release are handled by w_method as usual. */
static u32 allocator(WObject *o,u32 slot,const u32 *a)
{
    static const u32 iid[]={2,0,0xc0,0x46000000};
    if (!slot) return w_query(o,a,w_guid(a[1],iid));
    if (slot==3 || (slot==4 && !a[1])) return w_ole(A_CoTaskMemAlloc,a+slot-2);
    if (slot==5 || (slot==4 && !a[2])) return w_ole(A_CoTaskMemFree,a+1);
    if (slot==4) { u32 args[]={a[1],a[2],0}; return w_heap(A_GlobalReAlloc,args); }
    if (slot==6) return w_heap(A_GlobalHandle,a+1) ? w_heap(A_GlobalSize,a+1) : UINT32_MAX;
    if (slot==7) return a[1] ? !!w_heap(A_GlobalHandle,a+1) : UINT32_MAX;
    return 0; /* HeapMinimize */
}

static const WClass *search(u32 type)
{
    static const WClass malloc_class={W_SHELL_ALLOC,allocator,NULL,{3,1,1,2,3,2,2,2,1}};
    if (type==W_SHELL_ALLOC) return &malloc_class;
    for (u32 i=0;w_packs[i];++i)
        for (const WClass *c=w_packs[i]->classes;c && c->type;++c)
            if (c->type==type) return c;
    return NULL;
}

static const WClass *lookup(u32 type)
{
    static const WClass *known[256];
    if (type>=256) return search(type);
    if (!known[type]) known[type]=search(type);
    return known[type];
}

WObject w_objects[W_OBJECTS];
u32 w_object_count;
/* Every synthetic interface occupies at least 164 bytes in the monotonic
 * internal heap. No two live base addresses can share a 128-byte bucket.
 * After a rewind the slot may have changed. Reindex the restored objects,
 * and reject stale buckets by exact VA and live reference count. */
enum { COM_HEAP=0x20000000u, COM_BYTES=W_HEAP_LIMIT-COM_HEAP };
static u16 slots_by_va[COM_BYTES/128];

void w_reindex_objects(void)
{
    for (u32 i=0;i<w_object_count;++i) if (w_objects[i].refs)
        slots_by_va[(w_objects[i].va-COM_HEAP)/128]=(u16)i;
}

WObject *w_lookup_object(u32 va)
{
    if (va-COM_HEAP>=COM_BYTES) return NULL;
    u32 i=slots_by_va[(va-COM_HEAP)/128];
    WObject *o=w_objects+i;
    return i<w_object_count && o->refs && o->va==va ? o : NULL;
}
/* Monotonic hints include every slot ever used for a sound buffer.
 * No invalidation on restore: the mixer rechecks the live slot. */
u64 w_buffer_slots[W_OBJECTS/64];

WObject *w_create(u32 type,u32 out)
{
    for (u32 i=0;i<w_object_limit;++i) if (!w_objects[i].refs) {
        WObject *o=w_objects+i;
        memset(o,0,sizeof *o);
        o->type=type; o->refs=1;
        if (type==W_BUFFER) w_buffer_slots[i/64]|=1ull<<(i%64);
        if (i>=w_object_count) w_object_count=i+1;
        const WClass *cls=lookup(type);
        u32 slots=type>=10 ? 64 : 40;
        if (cls) for (u32 j=slots;j<sizeof cls->words;++j) if (cls->words[j]) slots=j+1;
        o->va=w_alloc(4+4*slots);
        slots_by_va[(o->va-COM_HEAP)/128]=(u16)i;
        wr32(o->va,o->va+4);
        for (u32 j=0;j<slots;++j) wr32(o->va+4+j*4,0xa0000000u|(type<<8)|j);
        if (out) wr32(out,o->va);
        return o;
    }
    w_fail("COM capacity",out);
}

WObject *w_object(u32 va,u32 type)
{
    WObject *o=w_lookup_object(va);
    if (o && o->type==type) return o;
    w_fail("invalid COM receiver",va);
}

void w_release(WObject *o)
{
    if (--o->refs) return;
    const WClass *cls=lookup(o->type);
    if (cls && cls->drop) cls->drop(o);
}

void w_method(XbCpu *c,u32 token)
{
    u32 type=(token&0xfffffff)>>8,slot=token&255,a[20]={0};
    const WClass *cls=lookup(type);
    if (!cls || slot>=sizeof cls->words || !cls->words[slot]) w_fail("unknown COM method",token);
    u32 n=cls->words[slot];
    w_advance(0);
    w_args(c,a,n);
    WObject *o=w_object(a[0],type);
    u32 before=w_frames,result;
    /* A flip or mip chain keeps its members until the root goes. Releasing one
     * at zero returns zero, so AddRef-and-count teardown loops stay safe. */
    if (slot==1) result=++o->refs-o->owned;
    else if (slot==2) {
        if (o->refs>o->owned) w_release(o);
        result=o->refs ? o->refs-o->owned : 0;
    }
    else result=cls->method(o,slot,a);
    if (w_trace && result>>31) fprintf(stderr,"COM class %x method %u returned %08x\n",type,slot,result);
    w_abi(c,result,n);
    if (w_first && w_nonblank) w_finish(0);
    if (before!=w_frames) w_park();
}
