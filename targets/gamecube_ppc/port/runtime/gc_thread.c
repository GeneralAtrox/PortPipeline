/* The OS's threads as host fibers. A guest thread's registers live in the translated code's C locals, so a thread is a
 * host stack: each OSContext the OS switches through is bound to the fiber that runs it.
 *
 * OSSaveContext (a host role wrapped around its translated body, which fills the context) binds the context to the
 * running fiber and stamps its SRR0. OSLoadContext (a host role: its rfi) then means one of three things:
 *   - the running fiber's own context: the return from an interrupt (or a yield to itself): EE from the context's SRR1;
 *   - a context bound to another fiber (stamp intact): that fiber resumes where it switched away, in its own OSLoadContext;
 *   - a context never saved here (OSCreateThread's, SRR0 the thread's function): a new fiber runs the function on the
 *     context's stack with its r3 and r4, then its link register (OSExitThread) with the result.
 * A fiber whose context is started again (a thread re-created on the same OSThread) is deleted once nothing is bound to it.
 *
 * Nearest existing: targets/xbox360_ppc/port/runtime/xb_call.c (the Xbox 360 kit's guest threads as host threads; the
 * GameCube's OS switches cooperatively, so fibers keep the console's one-at-a-time order). */
#include <windows.h>
#include <malloc.h>
#include <intrin.h>
#include "gc_rewind_internal.h"
#include <string.h>
#include "gc.h"
#include "base.h"

#define FIB_N 64u
#define BIND_N 256u
#define FIB_STACK (64u << 20)

typedef struct Fib {
    void *h;
    u32 *refs; /* one reference per live binding table or checkpoint */
    CONTEXT cpu;
    u8 *top;
    u32 sp, depth;
    GcIrqFrame *irq_frame;
    int ee, used;
    u32 entry, stack, r3, r4, lr, ee0;
} Fib;

static Fib s_fib[FIB_N];
static u32 s_cur, s_stamp, s_switches, s_started, s_reaped;
typedef struct Binding { u32 ctx, fib; } Binding;
static Binding s_bind[BIND_N];

struct GcThreads {
    Fib fib[FIB_N];
    Binding bind[BIND_N];
    u32 cur;
    u8 *stack[FIB_N];
};

static void *s_manager;
static void (*s_work)(void);
static GcThreads *volatile s_resume;
static u32 s_restoring;

static void drop(Fib *f)
{
    if (f->refs && !--*f->refs) {
        DeleteFiber(f->h);
        free(f->refs);
    }
}

#ifdef _M_X64
/* SwitchToFiber owns its opaque switch frame. Let Windows return through
 * that frame first. On the destination fiber, move below BOTH the old and
 * new stack before replacing any live bytes. This function never returns. */
static __declspec(noinline) void install(void)
{
    Fib *f = &s_fib[s_restoring];
    u8 *low = (u8 *)f->cpu.Rsp;
    u8 *here = _AddressOfReturnAddress();
    volatile u8 *below = _alloca((here > low ? (size_t)(here - low) : 0) + 4096);
    below[0] = 0;
    memcpy(low, s_resume->stack[s_restoring], (size_t)(f->top - low));
    RtlRestoreContext(&f->cpu, NULL);
}
#endif

static __declspec(noinline) void park(Fib *from, void *to)
{
#ifdef _M_X64
    if (s_manager) {
        from->top = ((NT_TIB *)NtCurrentTeb())->StackBase;
        RtlCaptureContext(&from->cpu);
        /* install returns here. Park again until all siblings are ready. */
        if (s_resume) to = s_manager;
    }
#else
    (void)from;
#endif
    SwitchToFiber(to);
#ifdef _M_X64
    if (s_resume) install();
#endif
}

static void WINAPI manager_main(void *unused)
{
    (void)unused;
    for (;;) {
        s_work();
        SwitchToFiber(s_fib[s_cur].h);
    }
}

/* The window pump can convert the game thread before the first OSContext
 * switch. Converting it twice returns NULL. Keep the original handle even
 * if a later switch starts on a guest fiber. */
static int bind_main_fiber(void)
{
    if (!s_fib[0].h)
        s_fib[0].h = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(NULL);
    return s_fib[0].h != NULL;
}

int gc_thread_manager(void (*work)(void))
{
    if (!bind_main_fiber()) return 0;
    s_work = work;
    s_manager = CreateFiberEx(65536, 1 << 20, FIBER_FLAG_FLOAT_SWITCH, manager_main, NULL);
    return s_manager != NULL;
}

void gc_thread_park(void) { park(&s_fib[s_cur], s_manager); }

void gc_thread_finish(void)
{
    if (s_manager) DeleteFiber(s_manager);
    s_manager = NULL;
}

void gc_thread_release(GcThreads *saved)
{
    if (!saved) return;
    for (u32 i = 0; i < FIB_N; i++) {
        drop(&saved->fib[i]);
        free(saved->stack[i]);
    }
    free(saved);
}

GcThreads *gc_thread_capture(size_t *bytes)
{
    GcThreads *saved = calloc(1, sizeof *saved);
    if (!saved) return NULL;
    saved->cur = s_cur;
    memcpy(saved->bind, s_bind, sizeof s_bind);
    *bytes = sizeof *saved;
    for (u32 i = 0; i < FIB_N; i++) {
        Fib *f = &s_fib[i];
        if (!f->used) continue;
#ifdef _M_X64
        u8 *low = (u8 *)f->cpu.Rsp;
        size_t n = (size_t)(f->top - low);
        if (!low || !n || !(saved->stack[i] = malloc(n))) {
            gc_thread_release(saved);
            return NULL;
        }
        memcpy(saved->stack[i], low, n);
        *bytes += n;
#endif
        saved->fib[i] = *f;
        if (f->refs) ++*f->refs;
    }
    return saved;
}

void gc_thread_restore(GcThreads *saved)
{
    /* The manager is the only running fiber. Even the former active one
     * can now be retired, and any reaped OSContext can return to its slot. */
    for (u32 i = 0; i < FIB_N; i++) drop(&s_fib[i]);
    memcpy(s_fib, saved->fib, sizeof s_fib);
    memcpy(s_bind, saved->bind, sizeof s_bind);
    s_cur = saved->cur;
    s_resume = saved;
    for (u32 i = 0; i < FIB_N; i++) {
        if (!s_fib[i].used) continue;
        if (s_fib[i].refs) ++*s_fib[i].refs;
        s_restoring = i;
        SwitchToFiber(s_fib[i].h);
    }
    s_resume = NULL;
}

void gc_thread_init(void)
{
    for (unsigned i = 0; i < gc_fn_count; i++)
        if (gc_fn_table[i].role == GC_ROLE_CTX_SAVE) s_stamp = gc_fn_table[i].addr;
    s_fib[0].used = 1;
}

static int bound(u32 ctx)
{
    for (u32 i = 0; i < BIND_N; i++)
        if (s_bind[i].ctx == ctx) return (int)i;
    return -1;
}

static void bind(u32 ctx, u32 fib)
{
    int b = bound(ctx);
    if (b < 0) b = bound(0);
    if (b < 0) gc_stop("threads", "more than 256 thread contexts", ctx);
    s_bind[b].ctx = ctx;
    s_bind[b].fib = fib;
}

static void switch_to(u32 n)
{
    Fib *me = &s_fib[s_cur];
    me->sp = gc_sp;
    me->depth = gc_call_depth();
    me->ee = gc_irq_enabled();
    me->irq_frame = gc_irq_frame();
    s_cur = n;
    s_switches++;
    /* A handler can schedule another thread before it returns on this fiber. */
    gc_irq_set_frame(s_fib[n].irq_frame);
    park(me, s_fib[n].h);
    me = &s_fib[s_cur]; /* back: whoever switched here set s_cur to this fiber */
    gc_sp = me->sp;
    gc_call_depth_set(me->depth);
    gc_irq_set_enabled(me->ee);
}

static void WINAPI fiber_main(void *p)
{
    Fib *f = &s_fib[(u32)(UINT_PTR)p];
    TcArgs a;
    u32 r;
    gc_sp = f->stack;
    gc_call_depth_set(0);
    gc_irq_set_enabled(f->ee0);
    memset(&a, 0, sizeof a);
    a.r[0] = f->r3;
    a.r[1] = f->r4;
    r = tc_call(f->entry, &a);
    memset(&a, 0, sizeof a);
    a.r[0] = r;
    (void)tc_call(f->lr, &a);
    gc_stop("thread_return", "a guest thread returned past its exit", f->entry);
}

static void reap(u32 n)
{
    for (u32 i = 0; i < BIND_N; i++)
        if (s_bind[i].ctx && s_bind[i].fib == n) return;
    if (n == 0 || n == s_cur || !s_fib[n].used) return;
    drop(&s_fib[n]);
    memset(&s_fib[n], 0, sizeof s_fib[n]);
    s_reaped++;
}

static u32 start(u32 ctx)
{
    u32 n = 1;
    while (n < FIB_N && s_fib[n].used) n++;
    if (n >= FIB_N) gc_stop("threads", "more than 64 guest threads at once", ctx);
    s_fib[n].used = 1;
    s_fib[n].entry = rd32(ctx + 0x198u);
    s_fib[n].stack = rd32(ctx + 4u);
    s_fib[n].r3 = rd32(ctx + 0xCu);
    s_fib[n].r4 = rd32(ctx + 0x10u);
    s_fib[n].lr = rd32(ctx + 0x84u);
    s_fib[n].ee0 = rd32(ctx + 0x19Cu) >> 15 & 1u;
    if (!bind_main_fiber()) gc_stop("threads", "cannot bind the main fiber", ctx);
    s_fib[n].refs = malloc(sizeof *s_fib[n].refs);
    if (!s_fib[n].refs) gc_stop("threads", "cannot retain fiber", ctx);
    *s_fib[n].refs = 1;
    s_fib[n].h = CreateFiberEx(64u << 10, FIB_STACK, 0, fiber_main, (void *)(UINT_PTR)n);
    if (!s_fib[n].h) gc_stop("threads", "the host could not make a fiber", ctx);
    if (s_started++ < 16) port_log("thread: context %08x starts %08x on stack %08x (fiber %u)\n", ctx, s_fib[n].entry, s_fib[n].stack, n);
    return n;
}

static void stamp(u32 ctx, int ee)
{
    wr32(ctx + 0x198u, s_stamp);
    wr32(ctx + 0x19Cu, ee ? 0x9032u : 0x1032u);
}

/* The context an interrupt is taken in: it belongs to the running fiber, and its return re-enables EE */
void gc_thread_irq_context(u32 ctx)
{
    bind(ctx, s_cur);
    stamp(ctx, 1);
}

void gc_ctx_save(const GcFn *f, const TcArgs *a, GcRet *o)
{
    u32 ctx = a->r[0];
    f->fn(a, o);
    bind(ctx, s_cur);
    stamp(ctx, gc_irq_enabled());
    o->kind = 1;
    o->r3 = 0;
}

void gc_ctx_load(const TcArgs *a, GcRet *o)
{
    u32 ctx = a->r[0], n;
    int b = bound(ctx);
    o->kind = 1;
    o->r3 = rd32(ctx + 0xCu);
    if (b >= 0 && s_stamp && rd32(ctx + 0x198u) == s_stamp) {
        n = s_bind[b].fib;
        if (n == s_cur) {
            gc_irq_set_enabled((int)(rd32(ctx + 0x19Cu) >> 15 & 1u));
            gc_irq_return(ctx);
            return;
        }
        switch_to(n);
        return;
    }
    if (b >= 0) {
        u32 old = s_bind[b].fib;
        s_bind[b].ctx = 0;
        reap(old);
    }
    n = start(ctx);
    bind(ctx, n);
    switch_to(n);
}

void gc_thread_report(void)
{
    u32 live = 0;
    for (u32 i = 0; i < FIB_N; i++) live += s_fib[i].used != 0;
    port_log("threads: %u started, %u live fibers, %u switches, %u reaped; running fiber %u\n", s_started, live, s_switches, s_reaped, s_cur);
}
