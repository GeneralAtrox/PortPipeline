/* Reverse deltas between XFB boundaries. One rolling RAM mirror supplies
 * the previous contents of watched pages, including repeated writes. Guest
 * stores stop while the manager fiber owns the console, long enough to copy
 * the written pages: a worker compares and packs them (gc_rewind_pack.h).
 * No disk state. */
#include <windows.h>
#include <stdlib.h>
#include <malloc.h>
#include "rewind_limits.h"
#include "gc_rewind_internal.h"
#include "host.h"
#include "session.h"
#include "frame_diag.h"
#include "rewind.h"

const char *host_online_locked(void);

/* Allow an extra window of links for a sparse left-edge predecessor. */
enum { STEP = 30, HZ = 60, SLOTS = 2 * REWIND_LONGEST + 2, PAGE_BYTES = 4096,
       RAM = GC_MEM1_SIZE + GC_ARAM_SIZE, PAGES = RAM / PAGE_BYTES };

typedef struct Slot {
    u32 frame, pages, tick;
    u64 bytes, graphics;
    u16 *index;
    u8 *delta, *device;
    GcThreads *threads;
    GcGpu *gpu;
    void *rels;
    SessionCursor cursor;
} Slot;

static Slot s_ring[SLOTS];
static u32 s_count;
static u64 retained;
static u8 *s_shadow;
static void *s_dirty[PAGES];
static int s_watch, s_restored, s_reserved;
/* The newest slot's undo link is still the worker's (settle); what its log line says of the capture */
static int s_unsettled;
static struct { size_t state, stacks; double ms; u32 vi; int baseline; } s_note;
static volatile LONG s_request;
static u32 s_target;
static DWORD s_owner;

static int allowed(void)
{
    return (!host_fixed_clock() || gc_state_test) && !session_replaying() && !host_online_locked();
}

/* Proofs use 30 XFBs per second. Live games render at varying rates. */
static u32 now(void)
{
    return gc_rewind_test_clock || gc_rewind_live_test ? gc_frame_number() * (HZ / STEP) : gc_vi_retraces();
}

static int safe(void) { return s_owner && rewind_enabled() && allowed() && !gc_exi_writing(); }
static u64 clock_ms(void) { return (u64)now() * 1000 / HZ; }
static u32 seek_frame(u32 vb, int queue)
{
    if (!safe()) return 0;
    for (u32 i = s_count; i; --i) {
        u32 frame = s_ring[i-1].frame;
        if (frame > vb || !s_ring[i-1].device) continue;
        if (queue && InterlockedCompareExchange(&s_request, (LONG)frame, 0)) return 0;
        return frame;
    }
    return 0;
}
static void discard_history(void);
static void usage(RewindUsage *u, unsigned seconds);
static const ConsoleRewindOps s_ops = {
    .safe = safe, .step_back = gc_rewind_step_back, .seek = seek_frame, .clock_ms = clock_ms,
    .usage = usage, .discard = discard_history
};

static u8 *guest(u32 offset)
{
    return offset < GC_MEM1_SIZE ? gc_mem1 + offset : gc_aram + (offset - GC_MEM1_SIZE);
}

void gc_devices(GcState *s)
{
#define VISIT(name) gc_state_##name(s);
    GC_MODULES(VISIT)
    gc_state_record(s);
#undef VISIT
}

static void release_state(Slot *p)
{
    gc_thread_release(p->threads);
    gc_gpu_release(p->gpu);
    gc_rel_release(p->rels);
    free(p->device);
    p->threads = NULL;
    p->gpu = NULL;
    p->rels = p->device = NULL;
}

static void release(Slot *p)
{
    retained -= p->bytes;
    release_state(p);
    free(p->index);
    free(p->delta);
    memset(p, 0, sizeof *p);
}

static void pack_abandon(void);
static void discard_history(void)
{
    pack_abandon();
    s_unsettled = 0;
    InterlockedExchange(&s_request, 0);
    s_target = 0;
    while (s_count) release(&s_ring[--s_count]);
    free(s_shadow);
    s_shadow = NULL;
    retained = 0;
}

void gc_rewind_barrier(void)
{
    discard_history();
    if (console_rewind_ops == &s_ops) rewind_reset();
}

static int watched(u8 *base, u32 size, u32 *n)
{
    ULONG_PTR count = size / PAGE_BYTES;
    DWORD granularity;
    if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, base, size, s_dirty + *n, &count, &granularity) ||
        granularity != PAGE_BYTES) return 0;
    *n += (u32)count;
    return 1;
}

static void reset_watch(void)
{
    if (s_watch && (ResetWriteWatch(gc_mem1, GC_MEM1_SIZE) || ResetWriteWatch(gc_aram, GC_ARAM_SIZE))) {
        port_log("gc rewind: write watch unavailable, comparing pages\n");
        s_watch = 0;
    }
}

static u32 harvest(void)
{
    u32 n = 0;
    if (s_watch && watched(gc_mem1, GC_MEM1_SIZE, &n) && watched(gc_aram, GC_ARAM_SIZE, &n)) return n;
    /* This also covers partial failure after the first reset. */
    s_watch = 0;
    n = 0;
    for (u32 off = 0; off < RAM; off += PAGE_BYTES)
        if (memcmp(guest(off), s_shadow + off, PAGE_BYTES)) s_dirty[n++] = guest(off);
    return n;
}

static uintptr_t page_offset(const u8 *src)
{
    uintptr_t off = (uintptr_t)src - (uintptr_t)gc_mem1;
    return off < GC_MEM1_SIZE ? off : GC_MEM1_SIZE + ((uintptr_t)src - (uintptr_t)gc_aram);
}

#include "gc_rewind_pack.h"
#include "gc_rewind_history.h"

static int save_pages(void)
{
    if (s_count) return pack_stage(s_dirty, harvest());
    memcpy(s_shadow, gc_mem1, GC_MEM1_SIZE);
    memcpy(s_shadow + GC_MEM1_SIZE, gc_aram, GC_ARAM_SIZE);
    reset_watch();
    return 1;
}

/* Wait for the worker and give the newest slot its undo link. Before the
 * next capture, a restore or the budget: they need the mirror and the sizes. */
static void settle(void)
{
    if (!s_unsettled) return;
    pack_drain();
    s_unsettled = 0;
    if (pack.failed) {
        gc_rewind_barrier();
        port_log("gc rewind: dropped history, no memory for its pages\n");
        return;
    }
    Slot *p = &s_ring[s_count - 1];
    p->pages = pack.pages, p->index = pack.index, p->delta = pack.delta;
    pack.pages = 0, pack.index = NULL, pack.delta = NULL;
    u64 link = (u64)p->pages * (PAGE_BYTES + sizeof *p->index);
    p->bytes += link;
    retained += link;
    fit_budget();
    if (!s_count) return;
    p = &s_ring[s_count - 1];
    RewindUsage costs = rewind_usage();
    port_log("gc rewind: frame=%u vi=%u %s pages=%u bytes=%u state=%zu stacks=%zu capture_ms=%.3f pack_ms=%.3f retained=%llu links=%u points=%u ram=%llu gpu=%llu span_ms=%llu\n",
             p->frame, s_note.vi, s_note.baseline ? "baseline" : s_watch ? "watch" : "diff",
             p->pages, s_note.baseline ? (u32)RAM : p->pages * PAGE_BYTES, s_note.state, s_note.stacks,
             s_note.ms, s_note.baseline ? 0.0 : pack.ms, retained, s_count,
             costs.points, costs.ram, costs.gpu, (u64)(p->tick - s_ring[0].tick) * 1000 / HZ);
}

static void capture(void)
{
    LARGE_INTEGER begin;
    size_t stacks = 0;
    GcState state = {0};
    settle();
    QueryPerformanceCounter(&begin);
    u32 tick = now();
    thin_history(tick);
    if (s_count == SLOTS) evict();
    if (!s_shadow) {
        s_shadow = malloc(RAM);
        if (!s_shadow) return;
        retained = RAM;
        s_watch = 1;
    }
    Slot *p = &s_ring[s_count];
    memset(p, 0, sizeof *p);
    p->frame = gc_frame_number();
    p->tick = tick;
    gc_devices(&state);
    p->device = malloc(state.used);
    p->threads = gc_thread_capture(&stacks);
    p->rels = gc_rel_capture();
    if (!p->device || !p->threads || !p->rels || !gc_gpu_capture(&p->gpu) || !save_pages()) {
        release(p);
        gc_rewind_barrier();
        port_log("gc rewind: dropped history after capture failure\n");
        return;
    }
    state.data = p->device;
    state.used = 0;
    gc_devices(&state);
    session_cursor(&p->cursor);
    p->graphics = gc_gpu_bytes(p->gpu);
    p->bytes = state.used + stacks + _msize(p->rels) + p->graphics;
    retained += p->bytes;
    s_note.baseline = !s_count;
    s_note.state = state.used, s_note.stacks = stacks, s_note.vi = gc_vi_retraces();
    ++s_count;
    s_unsettled = 1;
    if (!s_note.baseline) pack_submit();
    s_note.ms = ms_since(&begin);
    /* A windowed run takes the result in at a later tick. Checks keep
     * the ring's contents and log lines at the tick of the capture. */
    if (s_note.baseline || host_headless()) settle();
}

static void restore(void)
{
    settle();
    u32 from = gc_frame_number(), keep = s_count;
    while (keep && (s_ring[keep - 1].frame > s_target || !s_ring[keep - 1].device)) keep--;
    if (!keep) return;
    Slot *p = &s_ring[keep - 1];
    /* GPU validation and allocation are the last fallible operations. */
    if (!gc_gpu_restore(p->gpu, 0)) {
        port_log("gc rewind: incompatible render targets, dropping history\n");
        gc_rewind_barrier();
        return;
    }
    while (s_count > keep) {
        Slot *q = &s_ring[--s_count];
        for (u32 i = 0; i < q->pages; i++)
            memcpy(s_shadow + q->index[i] * PAGE_BYTES, q->delta + i * PAGE_BYTES, PAGE_BYTES);
        release(q);
    }
    /* Also discard uncheckpointed writes since the last boundary. */
    memcpy(gc_mem1, s_shadow, GC_MEM1_SIZE);
    memcpy(gc_aram, s_shadow + GC_MEM1_SIZE, GC_ARAM_SIZE);
    gc_pages_mark(0, GC_MEM1_SIZE);
    reset_watch();
    GcState state = {p->device, 0, 1};
    gc_devices(&state);
    gc_rel_restore(p->rels);
    gc_thread_restore(p->threads);
    session_truncate(&p->cursor);
    frame_diag_truncate(p->frame);
    gc_ai_resync();
    gc_clock_reanchor();
    s_restored = 1;
    port_log("gc rewind: restored %u -> %u, vi=%u, reads=%u\n", from, p->frame, gc_vi_retraces(), session_reads());
}

static void work(void)
{
    if (gc_state_work()) return;
    if (s_target) restore();
    else capture();
}

int gc_rewind_init(void)
{
#if defined(__SANITIZE_ADDRESS__) || !defined(_M_X64)
    return 0;
#else
    if (s_owner) return 1;
    if (!allowed() || !gc_mem1 || !gc_aram) return 0;
    /* A software stack rewind cannot restore a hardware shadow stack. */
    PROCESS_MITIGATION_USER_SHADOW_STACK_POLICY policy = {0};
    if (GetProcessMitigationPolicy(GetCurrentProcess(), ProcessUserShadowStackPolicy, &policy, sizeof policy) &&
        policy.EnableUserShadowStack) return 0;
    /* Manual save states need the manager even when gameplay rewind is off. */
    if (!gc_thread_manager(work)) return 0;
    console_rewind_ops = &s_ops;
    s_owner = GetCurrentThreadId();
    return 1;
#endif
}

int gc_rewind_step_back(int seconds)
{
    if (!safe() || seconds < 1 || (unsigned)seconds > rewind_seconds()) return 0;
    u32 tick = now();
    for (u32 i = s_count; i; --i) {
        Slot *p = &s_ring[i-1];
        if (!p->device || tick - p->tick < (u32)seconds * HZ) continue;
        return InterlockedCompareExchange(&s_request, (LONG)p->frame, 0) == 0;
    }
    return 0;
}

void gc_rewind_tick(void)
{
    if (!s_owner) return;
    if (!allowed() || gc_exi_writing()) {
        gc_rewind_barrier();
        return;
    }
    int enabled = rewind_enabled();
    if (!enabled && s_shadow) discard_history();
    if (enabled && !host_fixed_clock()) {
        if (s_unsettled && !pack_busy()) settle();
        s_reserved = 1;
        gc_gpu_reserve(planned_points(), !host_headless());
    } else if (s_reserved) {
        s_reserved = 0;
        gc_gpu_reserve(0, 0);
    }
    if (gc_state_tick() || !enabled || host_fixed_clock()) return;
    u32 frame = gc_frame_number();
    s_target = (u32)InterlockedExchange(&s_request, 0);
    if (s_target && (!s_count || s_ring[0].frame > s_target)) {
        port_log("gc rewind: insufficient history at %u\n", frame);
        s_target = 0;
    }
    /* Proof commands specify XFB boundaries. Live titles can render at
     * different rates, so use the VI clock for one-second intervals. */
    if (!s_target) {
        if (gc_rewind_test_clock || gc_rewind_live_test) {
            if (frame % STEP) return;
        } else if (s_count && now() - s_ring[s_count-1].tick < HZ) return;
    }
    gc_thread_park();
    if (s_restored) {
        s_restored = 0;
        gc_rewind_proof(1);
    }
}

void gc_rewind_shutdown(void)
{
    if (GetCurrentThreadId() != s_owner) return;
    gc_rewind_barrier();
    if (console_rewind_ops == &s_ops) console_rewind_ops = NULL;
    pack_stop();
    gc_state_end();
    gc_gpu_reserve(0, 0);
    s_reserved = 0;
    gc_thread_finish();
    s_owner = 0;
}
