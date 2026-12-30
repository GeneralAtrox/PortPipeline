/* Generated fast code uses modular guest offsets. Checked builds retain
 * the grouped checks and precise fallback at the faulting instruction. */
#ifndef W32_FAST_H
#define W32_FAST_H
#include "w32.h"

/* Per page: this page permits the access, or this page and the next do.
 * A page holding translated code is never writable here. */
enum { W_R1 = 1, W_W1 = 2, W_R2 = 4, W_W2 = 8 };
extern u8 w_access[1<<20];
extern u32 w_backs;
extern volatile u32 w_watch; /* w_watch: code has changed, or calls are traced */

int w_range(u32 va,u32 size,int write);
int w_stale(XbCpu *c,u32 segments,u32 first,u32 last);
void w_tick(XbCpu *c,u32 esp);

/* A group spans at most one page, so it touches at most two. */
#define W_READ(a,n) ((w_access[(u32)(a)>>12]&W_R2) || w_range((u32)(a),n,0))
#define W_WRITE(a,n) ((w_access[(u32)(a)>>12]&W_W2) || w_range((u32)(a),n,1))
#define W_PAGE(p,bit) (w_access[p]&(bit))
#define W_BAIL(at) { pc=(at); goto bail; }
#if W_FLAT_ARENA
/* SEH owners and their callees need precise guest PC and registers. The
 * generation scan is cold until the first mutation or tracing request. */
#define W_PRECISE(segments,first,last) \
    (w_thread->seh_depth || (c->seg_null&(segments)) || (w_watch && w_stale(c,segments,first,last)))
#define W_INVALID(test) 0
#define W_CELL(type,a) (*(volatile type __unaligned *)(ram+(u32)(a)))
#define W_RD8(a) ((u32)W_CELL(u8,a))
#define W_RD16(a) ((u32)W_CELL(u16,a))
#define W_RD32(a) W_CELL(u32,a)
#define W_RD64(a) W_CELL(u64,a)
#define W_WR8(a,v) (W_CELL(u8,a)=(u8)(v))
#define W_WR16(a,v) (W_CELL(u16,a)=(u16)(v))
#define W_WR32(a,v) (W_CELL(u32,a)=(u32)(v))
#define W_WR64(a,v) (W_CELL(u64,a)=(u64)(v))
#else
#define W_INVALID(test) (test)
#ifdef W32_MEM_H
#define W_PRECISE(segments,first,last) (w_thread->seh_depth || W_STALE(segments,first,last))
#else
#define W_PRECISE W_STALE
#endif
#define W_RD8(a) w_get8(ram+(u32)(a))
#define W_RD16(a) w_get16(ram+(u32)(a))
#define W_RD32(a) w_get32(ram+(u32)(a))
#define W_RD64(a) w_get64(ram+(u32)(a))
#define W_WR8(a,v) w_put8(ram+(u32)(a),v)
#define W_WR16(a,v) w_put16(ram+(u32)(a),v)
#define W_WR32(a,v) w_put32(ram+(u32)(a),v)
#define W_WR64(a,v) w_put64(ram+(u32)(a),v)
#define W_STALE(segments,first,last) \
    ((w_watch|(c->seg_null&(segments))) && w_stale(c,segments,first,last))
#endif
#ifdef W32_VERIFY_LEAVES
extern int w_verify_leaves;
#define W_VERIFY_CALL w_verify_leaves
#else
#define W_VERIFY_CALL 0
#endif
#define W_TICK() (!(++w_backs&2047u))
#ifdef __clang__
#define W_TAIL [[clang::musttail]] return
#else
#define W_TAIL return
#endif

static __forceinline u64 w_get64(const u8 *p) { u64 v; memcpy(&v,p,8); return v; }
static __forceinline void w_put64(u8 *p,u64 v) { memcpy(p,&v,8); }

/* The part of w_invoke that a direct call inside a live module needs. The
 * caller holds the module's depth, and only imports read site and token. */
static __forceinline void w_jump(XbCpu *c,void (*fn)(XbCpu *),u32 target)
{
    WThread *t=w_thread;
    u32 previous=t->target;
    t->fault_pc=0;
    t->target=target;
    t->ret=0;
    fn(c);
    t->fault_pc=0;
    t->target=previous;
}
typedef u64 (*WFastFn)(XbCpu *,u32,u32,u32);
typedef struct { WFastFn fn; u32 va,gen,id; u64 epoch; } WFastIC;
extern u64 w_ic_epoch;
WFastFn w_fast_entry(u32 index);
u64 w_icall_slow(XbCpu *c,u32 target,u32 site,u32 expected,WFastIC *ic);

static __forceinline u64 w_result(XbCpu *c) { return ((u64)c->esp<<32)|c->eax; }
static __forceinline void w_unpack(XbCpu *c,u64 pair)
{
    c->esp=(u32)(pair>>32);
    c->eax=(u32)pair;
}
static __forceinline u64 w_call(XbCpu *c,WFastFn fn,u32 target,u32 expected,u32 esp,u32 ecx,u32 edx)
{
    WThread *t=w_thread;
    u32 previous=t->target;
    t->fault_pc=0;
    t->target=target;
    t->ret=0;
    u64 pair=fn(c,esp,ecx,edx);
    t->fault_pc=0;
    t->target=previous;
    if (t->ret==expected) return pair;
    w_unpack(c,pair);
    w_continue(c,expected);
    return w_result(c);
}

#ifdef W32_MEM_H
static __forceinline u64 w_icall(XbCpu *c,u32 target,u32 site,u32 expected,WFastIC *ic,
                                  u32 esp,u32 ecx,u32 edx)
{
    /* A setjmp binding can appear after the slot was populated. */
    c->esp=esp; c->ecx=ecx; c->edx=edx;
    w_msvc_transfer(c,target);
    if (ic->va!=target || ic->gen!=w_code_gen || ic->epoch!=w_ic_epoch || !ic->fn ||
        w_trace_calls || !w_code_page(target))
        return w_icall_slow(c,target,site,expected,ic);
    WThread *t=w_thread;
    /* A recursive call or another fiber can replace this very slot. */
    u32 id=ic->id,prev=t->target,caller=t->site,token=t->token;
    t->fault_pc=0;
    t->site=site; t->token=t->target=target; t->ret=0;
    ++t->depth[id];
    u64 pair=ic->fn(c,esp,ecx,edx);
    --t->depth[id];
    t->fault_pc=0;
    t->site=caller; t->token=token; t->target=prev;
    if (t->ret==expected) return pair;
    w_unpack(c,pair);
    w_continue(c,expected);
    return w_result(c);
}
#endif

/* A whole forward REP MOVS or STOS, when every page permits it and the
 * destination does not feed the source. Otherwise 0 and nothing done. */
int w_movs(u32 to,u32 from,u32 count,u32 size,u32 down);
int w_stos(u32 to,u32 value,u32 count,u32 size,u32 down);
#endif
