/* The dispatcher's bookkeeping (gc_call.c), shared with translated code so that a call between two translated functions
 * runs it inline. The guest runs on one host thread, including interrupts and OS fibers. The watchdog and the sampler
 * only read the volatile words, so every increment is a plain single-writer store. */
#ifndef GC_CALL_STATE_H
#define GC_CALL_STATE_H

#define GC_STACK_N 512u
#define GC_RING_N 64u
#define GC_DEPTH_MAX 20000
#define GC_FN_MAX 65536u

extern volatile u64 gc_calls;
extern u32 gc_poll_bias; /* idle calls charged to the fixed clock, not to the executed-call counter */
extern volatile u32 gc_ring_at;
extern u32 gc_ring[GC_RING_N], gc_stack[GC_STACK_N];
extern volatile long gc_depth;
extern u32 gc_last_r3, gc_last_r4;
extern f64 gc_last_f1, gc_last_f2;
extern volatile u32 gc_irq_ready; /* a cause or a deferred completion waits: polled at the next call */
/* By call-table index. Traced: a hook or GC_CALL_WATCH wants the function's whole register pack. */
extern u8 gc_fn_touched[GC_FN_MAX], gc_fn_traced[GC_FN_MAX];
enum { GC_TRACE_WATCH = 1, GC_TRACE_HOOK = 2 };

__declspec(noreturn) void gc_too_deep(u32 target);

/* tc_rt.h's result and exit-register calls, answered here. An exit frame is the judge's: only f1 and f2 leave a body. */
#define tc_lastr() gc_last_r3
#define tc_lastr4() gc_last_r4
#define tc_lastf() gc_last_f1
#define tc_lastf2() gc_last_f2
#define tc_xr(k, value) ((void)(value))
#define tc_xrf(k, value) gc_exit_f(k, value)

static __forceinline void gc_exit_f(u32 k, f64 value)
{
    if (k == 1u) gc_rf1 = value; /* f1 at exit beside an integer result (gc_port_form.port_form, kind 4) */
    else if (k == 2u) gc_rf2 = value; /* f2 at exit: a second float result (frames.exit_f2), read by tc_lastf2 */
}

/* The part of a call's bookkeeping after its interrupt poll */
static __forceinline void gc_call_push(u32 index, u32 target)
{
    long d = gc_depth + 1;
    gc_fn_touched[index] = 1;
    if ((u32)d <= GC_STACK_N) gc_stack[d - 1] = target;
    gc_depth = d;
    if (d > GC_DEPTH_MAX) gc_too_deep(target);
}

static __forceinline void gc_call_pop(const GcRet *o)
{
    gc_last_f2 = gc_rf2;
    gc_depth = gc_depth - 1;
    if (o->kind == 1 || o->kind == 3 || o->kind == 4) gc_last_r3 = o->r3;
    if (o->kind == 2 || o->kind == 4) gc_last_f1 = o->f1;
    if (o->kind == 3) gc_last_r4 = o->r4;
}
#endif
