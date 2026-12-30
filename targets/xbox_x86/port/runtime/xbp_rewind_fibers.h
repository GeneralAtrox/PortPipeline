/* Private to xbp_thread.c. Capture the continuation before SwitchToFiber.
 * Never inspect Win32's opaque fiber or overwrite its saved switch frame.
 * On load each guest briefly runs on its own stack, pivots below both
 * continuations, restores the older one and immediately parks again. */
#include "xbp_rewind_internal.h"
#ifdef RW_FIBERS
#include <malloc.h>
#include <intrin.h>

static struct {
    u32 live;
    u64 now, next;
    s32 top;
} s_round;
static int s_visit;
static void *s_pins[RW_TOTAL][THREADS];
static CONTEXT s_context[THREADS];
static ULONG_PTR s_high[THREADS];
static const u8 *s_restore;
static CONTEXT *s_resume;

void xbp_net_clock(void) { s_round.now = xbp_now_ms(); }

/* The scheduler has stopped at a Swap. Hash guest continuations only.
 * XbF80 has four indeterminate tail bytes in MSVC, even on a value copy. */
void xbp_net_threads(RwState *s)
{
    RW(s_n); RW(s_cur); RW(s_made); RW(s_ended); RW(s_progress);
    RW(s_round.live); RW(s_round.now); RW(s_round.next); RW(s_round.top);
    for (u32 i = 0; i < s_n; ++i) {
        XbpThread *t = &s_t[i];
        XbCpu *c = &t->cpu;
        rw_bytes(s, c, offsetof(XbCpu, fs_base) + sizeof c->fs_base);
        for (u32 j = 0; j < 8; ++j) { RW(c->st[j].sig); RW(c->st[j].se); }
        RW(c->fcw); RW(c->fsw); RW(c->ftop); RW(c->fempty);
        RW(c->irq_disabled); RW(c->eflags_id);
        rw_bytes(s, &t->id, offsetof(XbpThread, missed_slices) + sizeof t->missed_slices - offsetof(XbpThread, id));
        RW(t->wake); RW(t->ran_ms); RW(t->turns); RW(t->stack);
    }
}

static void retire(void *fiber)
{
    for (unsigned j = 0; j < RW_TOTAL; ++j)
        for (unsigned i = 0; i < THREADS; ++i)
            if (s_pins[j][i] == fiber) return;
    DeleteFiber(fiber);
}

void rw_thread_drop(unsigned slot)
{
    for (unsigned i = 0; i < THREADS; ++i) {
        void *p = s_pins[slot][i];
        s_pins[slot][i] = NULL;
        if (p && p != s_t[i].fiber) retire(p);
    }
}

static __declspec(noinline) __declspec(noreturn) void jump_back(CONTEXT *ctx, const u8 *src, size_t size)
{
    memcpy((void *)ctx->Rsp, src, size);
    RtlRestoreContext(ctx, NULL);
    __assume(0);
}

/* The copy must run below the destination. The caller frame, including
 * its return address, may be overwritten. It is never unwound or used. */
static __declspec(noinline) __declspec(noreturn) void pivot(void)
{
    CONTEXT *ctx = s_resume;
    ULONG_PTR here = (ULONG_PTR)_AddressOfReturnAddress();
    volatile u8 *space = (volatile u8 *)_alloca((here > ctx->Rsp ? here - ctx->Rsp : 0) + 512);
    *space = 0;
    s_resume = NULL;
    jump_back(ctx, s_restore, s_high[s_cur] - ctx->Rsp);
}

static __declspec(noinline) void park_guest(void)
{
    ULONG_PTR low;
    if (!rw_enabled) {
        s_context[s_cur].Rsp = 0;
        SwitchToFiber(s_sched);
        return;
    }
    GetCurrentThreadStackLimits(&low, &s_high[s_cur]);
    RtlCaptureContext(&s_context[s_cur]);
    SwitchToFiber(s_sched);
    if (s_resume) pivot();
}
#undef resume_scheduler
#define resume_scheduler(t) park_guest()

void rw_park(void)
{
    s_visit = 1;
    s_t[s_cur].depth = xbp_call_depth_get();
    park_guest();
}

void rw_threads(RwState *s)
{
    void **pinned = s_pins[s->slot];
    if (s->load) {
        for (u32 i = 0; i < s_n; ++i)
            if (s_t[i].fiber && s_t[i].fiber != pinned[i]) retire(s_t[i].fiber);
        memset(s_t, 0, sizeof s_t);
    }
    RW(s_n); RW(s_cur); RW(s_made); RW(s_ended); RW(s_progress); RW(s_round);
    rw_bytes(s, s_t, sizeof *s_t * s_n);
    u32 current = s_cur;
    for (u32 i = 0; !s->failed && i < s_n; ++i) {
        if (!s_t[i].fiber) continue; /* never dispatched, or already reaped */
        /* Init normally precedes the first dispatch. A fiber parked before
         * tracking started has no continuation yet. */
        if (!s->load && !s_context[i].Rsp) { s->failed = 1; break; }
        pinned[i] = s_t[i].fiber;
        RW(s_context[i]); RW(s_high[i]);
        CONTEXT *ctx = &s_context[i];
        size_t bytes = s_high[i] - ctx->Rsp;
        if (bytes > FIBER_RESERVE) { s->failed = 1; break; }
        if (s->load) {
            s_cur = i;
            s_resume = ctx;
            s_restore = s->data + s->pos;
            SwitchToFiber(pinned[i]); /* pivot -> saved SwitchToFiber */
            s->pos += bytes;
        } else rw_bytes(s, (void *)ctx->Rsp, bytes);
    }
    s_cur = current;
    if (s->load) xbp_call_bind(s_t[current].stack, s_t[current].depth);
}
#else
#define retire(fiber) DeleteFiber(fiber)
void xbp_net_clock(void) {}
void rw_park(void) {}
void rw_threads(RwState *s) { s->failed = 1; }
void rw_thread_drop(unsigned slot) { (void)slot; }
#endif
