/* A call from a translated function to a function known when the C was generated, with tc_call's bookkeeping inline.
 * gt_ADDR is a translated function's typed entry: it takes the registers its body reads, returns its result and does
 * the bookkeeping itself, once per function. gx_ADDR, or a native function, is the thunk of the call table. */
#ifndef GC_DIRECT_CALL_H
#define GC_DIRECT_CALL_H

#include "gc_port.h"
#define GC_ENTER_HANDLED 2

/* The guest objects of one build share a compiler, so their own calls can use the ABI that passes six integers and
 * eight floats in registers and keeps none across a call. */
#ifdef __clang__
#define GC_GUEST __attribute__((sysv_abi))
#define GC_LIKELY(x) __builtin_expect(!!(x), 1)
#else
#define GC_GUEST
#define GC_LIKELY(x) (x)
#endif

/* Whether a call needs no interrupt poll, hook or watch. Those want the register pack, and a hook that the interrupt
 * registers must still see it, so such a call goes through tc_call. */
static __forceinline int gc_call_ready(u32 index)
{
    return GC_LIKELY(!gc_irq_ready && !gc_fn_traced[index] && (((u32)gc_calls + 1u + gc_poll_bias) & 511u));
}

static __forceinline void gc_call_enter(u32 index, u32 target)
{
    u32 at = gc_ring_at + 1u;
    gc_ring[at % GC_RING_N] = target;
    gc_ring_at = at;
    gc_calls = gc_calls + 1u;
    gc_call_push(index, target);
}

/* gx_ADDR runs inside a call the dispatcher entered, and its gt_ADDR enters that call itself: step back, then forward. */
static __forceinline void gc_thunk_enter(void)
{
    gc_ring_at = gc_ring_at - 1u;
    gc_calls = gc_calls - 1u;
    gc_depth = gc_depth - 1;
}

static __forceinline void gc_thunk_leave(void) { gc_depth = gc_depth + 1; }

/* The cold half of a typed call: one copy per object, so that a site only loads registers. */
static __inline __declspec(noinline) void gc_pack_call(u32 target, u32 r3, u32 r4, u32 r5, u32 r6, u32 r7, u32 r8, u32 r9, u32 r10,
                                                       f64 f1, f64 f2, f64 f3, f64 f4, f64 f5, f64 f6, f64 f7, f64 f8)
{
    TcArgs a = {{r3, r4, r5, r6, r7, r8, r9, r10}, {f1, f2, f3, f4, f5, f6, f7, f8}, {0}, {0}};
    tc_call(target, &a);
}

static __forceinline void gc_direct_call(u32 index, u32 target, GcThunk thunk, const TcArgs *a)
{
    GcRet o;
    if (!gc_call_ready(index)) {
        tc_call(target, a);
        return;
    }
    gc_call_enter(index, target);
    gc_last_r3 = a->r[0], gc_last_r4 = a->r[1], gc_last_f1 = a->f[0];
    gc_rf2 = a->f[1];
    gc_in_r12 = a->r12[0];
    o.kind = 0;
    thunk(a, &o);
    gc_call_pop(&o);
}

#define GC_DIRECT_CALL(name, type, result, index, thunk, target) \
void thunk(const TcArgs *a, GcRet *o); \
static __forceinline type name(const TcArgs *a) \
{ \
    gc_direct_call(index, target, thunk, a); \
    return result; \
}
#endif
