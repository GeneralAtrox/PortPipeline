#include "w32_history.h"
#include "w32_loader.h"
#include "w32_threads.h"

typedef struct { u32 lo,bytes,total,callbacks,align,active; } Template;
static Template blocks[32];

static void populate(WThread *t,u32 id)
{
    Template *b=blocks+id;
    if (!b->active || !t->teb || t->done) return;
    u32 vector=t->teb+1024;
    wr32(t->teb+44,vector);
    u32 block=(w_alloc(b->total+b->align)+b->align-1)&~(b->align-1);
    wr32(vector+id*4,block);
    if (b->bytes) memcpy(w_ptr(block,b->bytes,1),w_ptr(b->lo,b->bytes,0),b->bytes);
    if (b->total>b->bytes) memset(w_ptr(block+b->bytes,b->total-b->bytes,1),0,b->total-b->bytes);
}

void w_static_thread(WThread *t)
{
    for (u32 i=0;i<w_module_count;++i) populate(t,i);
}

void w_static_map(u32 id)
{
    const WModule *m=w_modules+id;
    u32 base=m->base,opt=base+rd32(base+60)+24;
    if (rd32(opt+92)<=9) return;
    u32 r=rd32(opt+168),n=rd32(opt+172);
    if (!r && !n) return;
    if (!r || r>=m->size || n<24 || n>m->size-r) w_fail("TLS directory",r);
    u32 p=base+r,lo=rd32(p),hi=rd32(p+4),idx=rd32(p+8),cb=rd32(p+12);
    u32 zero=rd32(p+16),align=(rd32(p+20)>>20)&15;
    if (idx-base>m->size-4 || hi<lo || (lo!=hi && (lo<base || hi>base+m->size)) ||
        (u64)(hi-lo)+zero>(1u<<24) || align==15) w_fail("TLS template",p);
    for (u32 q=cb;q;q+=4) {
        if (q-base>m->size-4) w_fail("TLS callbacks",q);
        u32 addr=rd32(q);
        if (!addr) break;
        if (w_owner(addr)!=id || !w_code_page(addr)) w_fail("TLS callback",addr);
    }
    blocks[id]=(Template){lo,hi-lo,hi-lo+zero,cb,align ? 1u<<(align-1) : 16,1};
    wr32(idx,id);
    for (u32 t=0;t<17;++t) populate(threads+t,id);
}

int w_static_active(u32 id) { return blocks[id].active!=0; }

void w_static_drop(u32 id)
{
    if (!blocks[id].active) return;
    blocks[id]=(Template){0};
    for (u32 i=0;i<17;++i) if (threads[i].teb) wr32(threads[i].teb+1024+4*id,0);
}

void w_static_call(u32 id,u32 reason)
{
    u32 args[]={w_modules[id].base,reason,0};
    for (u32 p=blocks[id].callbacks;p;p+=4) {
        if (w_owner(p)!=id || w_owner(p+3)!=id) w_fail("TLS terminator",p);
        u32 target=rd32(p);
        if (!target) break;
        w_callback(target,args,3,0);
    }
}

static u64 used;
static u32 generation[64];

void w_teb(WThread *t,u32 tid,u32 size)
{
    u32 stack=w_alloc(size), teb=w_alloc(4096);
    t->tid=tid; t->teb=teb;
    t->cpu.fs_base=teb; t->cpu.esp=stack+size-16;
    t->cpu.fcw=0x27f; /* Windows starts threads at 53 bits */
    t->cpu.fempty=0xff; t->cpu.mxcsr=0x1f80;
    xb_selector(&t->cpu,4);
    wr32(teb,UINT32_MAX); wr32(teb+4,stack+size); wr32(teb+8,stack);
    wr32(teb+24,teb); wr32(teb+32,1); wr32(teb+36,tid);
    w_static_thread(t);
}

u32 w_error(u32 code)
{
    wr32(w_thread->teb+0x34,code);
    return 0;
}

u32 w_tls(WApi api,const u32 *a)
{
    if (api==A_GetLastError) return rd32(w_thread->teb+0x34);
    if (api==A_TlsAlloc) {
        for (u32 i=0;i<64;++i) if (!(used&(1ull<<i))) {
            used|=1ull<<i; ++generation[i]; return i;
        }
        w_error(8); return UINT32_MAX;
    }
    u32 i=a[0];
    if (i>=64 || !(used&(1ull<<i))) return w_error(87);
    if (api==A_TlsFree) { used&=~(1ull<<i); return 1; }
    u32 cell=w_thread->teb+256+8*i;
    if (api==A_TlsSetValue) {
        wr32(cell,generation[i]); wr32(cell+4,a[1]); return 1;
    }
    w_error(0);
    return rd32(cell)==generation[i] ? rd32(cell+4) : 0;
}

void w_state_tls(Snapshot *s)
{
    SAVE(blocks);
    SAVE(used); w_state_fls(s);
    SAVE(generation);
}
