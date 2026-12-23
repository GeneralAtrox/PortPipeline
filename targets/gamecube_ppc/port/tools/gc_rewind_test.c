/* Standalone x64 MSVC test, run in a scratch directory. GC points at the target.
 * cl /std:c11 /W4 /WX /DTC_GC_PORT /I%GC%/runtime /I%GC%/port/runtime /I%BASE% ^
 *    %GC%/port/tools/gc_rewind_test.c %BASE%/rewind.c
 * Real Base dispatch, write watch and reverse deltas, with synthetic devices. */
#include <assert.h>
#include "../runtime/gc_rewind.c"
#include "save_state.h"

static u32 frame, vi, truncated, live, resets, state_ticks;
static void (*manager)(void);
u8 *gc_mem1, *gc_aram;
int gc_rewind_test_clock, gc_rewind_live_test, gc_state_test;
const PortConsole port_console = {.tick_hz = 60};
volatile long save_state_pending;

u32 port_vblank_count(void) { return frame; }
u32 gc_frame_number(void) { return frame; }
u32 gc_vi_retraces(void) { return vi; }
int host_fixed_clock(void) { return 0; }
int host_headless(void) { return 1; }
int session_replaying(void) { return 0; }
const char *host_online_locked(void) { return NULL; }
void host_notice(const char *msg) { fprintf(stderr, "%s\n", msg); abort(); }
void port_log(const char *fmt, ...) { (void)fmt; }
void port_setting_set(const char *key, const char *value)
{
    assert(!strcmp(key, "rewind-seconds") && strtoul(value, NULL, 10) == rewind_seconds());
}
int input_bind_held(unsigned id, const HostPad *pad) { (void)id; (void)pad; return 0; }
void rewind_modal(const char *path) { (void)path; }
void np_ui_modal(const char *path) { (void)path; }
void frame_diag_shutdown(void) {}
void frame_diag_reset(void) { ++resets; }
void frame_diag_truncate(u32 vb) { truncated = vb; }
size_t frame_history_bytes(void) { return 0; }
void session_cursor(SessionCursor *c) { c->reads = frame; }
void session_truncate(const SessionCursor *c) { assert(c->reads == frame); }
u32 session_reads(void) { return frame; }
int save_state_offered(void) { return 0; }
int save_state_rewind_capture(SaveStateStage *s) { (void)s; abort(); }
SaveStateIn *save_state_rewind_pack(const SaveStateStage *s, size_t *n) { (void)s; (void)n; abort(); }
void save_state_free(SaveStateIn *p) { (void)p; abort(); }
int save_state_apply(const SaveStateIn *p) { (void)p; abort(); }

#define STUB(name) void gc_state_##name(GcState *s) { (void)s; }
GC_MODULES(STUB)
void gc_state_record(GcState *s) { GC_FIELD(frame); GC_FIELD(vi); }
int gc_exi_writing(void) { return 0; }
int gc_state_tick(void) { ++state_ticks; return 0; }
int gc_state_work(void) { return 0; }
void gc_state_end(void) {}
void gc_clock_reanchor(void) {}
void gc_ai_resync(void) {}
void gc_pages_mark(u32 offset, u32 n) { assert(!offset && n == GC_MEM1_SIZE); }
void gc_rewind_proof(int restored) { assert(restored); }
int gc_thread_manager(void (*fn)(void)) { manager = fn; return 1; }
void gc_thread_park(void) { manager(); }
void gc_thread_finish(void) { manager = NULL; }
GcThreads *gc_thread_capture(size_t *bytes) { *bytes = 1; return malloc(1); }
void gc_thread_release(GcThreads *p) { free(p); }
void gc_thread_restore(GcThreads *p) { assert(p); }
void *gc_rel_capture(void) { return malloc(1); }
void gc_rel_release(void *p) { free(p); }
void gc_rel_restore(void *p) { assert(p); }
int gc_gpu_capture(GcGpu **p) { ++live; *p = malloc(1); return *p != NULL; }
void gc_gpu_release(GcGpu *p) { if (p) --live; free(p); }
int gc_gpu_restore(GcGpu *p, int boot) { return p && !boot; }
static u64 graphics = 18u << 20;
void gc_gpu_reserve(u32 points, int ahead) { assert(points <= SLOTS && !ahead); }
u64 gc_gpu_estimate(void) { return graphics; }
u64 gc_gpu_bytes(const GcGpu *p) { assert(p); return graphics; }

static void tick(u32 vb)
{
    frame = vb;
    vi = vb * 2;
    gc_mem1[0] = (u8)vb;
    gc_aram[GC_ARAM_SIZE - 1] = (u8)(vb / STEP);
    rewind_tick(vb);
    gc_rewind_tick();
}

int main(void)
{
    SetEnvironmentVariableA("DP_REWIND_MB", NULL);
    DWORD flags = MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH;
    gc_mem1 = VirtualAlloc(NULL, GC_MEM1_SIZE, flags, PAGE_READWRITE);
    gc_aram = VirtualAlloc(NULL, GC_ARAM_SIZE, flags, PAGE_READWRITE);
    assert(gc_rewind_init() && rewind_supported() && rewind_seconds() == 60);
    assert(rewind_option("--rewind-seconds", "0") == 2 && !rewind_enabled());
    tick(1);
    assert(!live && !s_shadow && !retained && state_ticks == 1 && !gc_rewind_step_back(1));
    assert(rewind_option("--rewind-60s", "on") == 2 && rewind_budget() == (1u << 30));
    for (u32 vb = STEP; vb <= 123 * STEP; ++vb) {
        tick(vb);
        if (vb < 121 * STEP) continue;
        assert(live == 39 && retained > (384u << 20) && retained <= rewind_budget());
        for (u32 t = vb - 60 * STEP; t <= vb; ++t) {
            u32 sec = t / STEP;
            if (sec < vb / STEP - 15 && !(sec % 2)) --sec;
            assert(rewind_checkpoint(t) == sec * STEP);
        }
    }
    assert(!rewind_checkpoint(63 * STEP - 1));
    rewind_resume(112 * STEP + 7);
    tick(frame + 1);
    assert(frame == 112 * STEP && truncated == frame && gc_mem1[0] == (u8)frame);
    rewind_resume(82 * STEP + 7);
    tick(frame + 1);
    assert(frame == 81 * STEP && truncated == frame && vi == frame * 2);
    assert(gc_mem1[0] == (u8)frame && gc_aram[GC_ARAM_SIZE - 1] == 81);
    assert(rewind_checkpoint(123 * STEP) == frame);
    assert(gc_rewind_step_back(5));
    u32 before = resets;
    rewind_set_enabled(0);
    tick(frame + 1);
    assert(!s_request && !live && !s_shadow && !retained && !rewind_checkpoint(frame) && resets == before);
    rewind_set_enabled(1);
    /* A delayed VI capture must not get folded into a three-second gap. */
    tick(STEP);
    tick(2 * STEP + 8);
    for (u32 i = 3; i <= 30; ++i) tick(i * STEP + 8);
    for (u32 t = STEP; t <= frame; ++t) {
        u32 found = rewind_checkpoint(t);
        assert(found && found <= t && t - found < 2 * STEP);
    }
    gc_rewind_barrier();
    /* The 2560x1600, 4x MSAA Skies log charged about 216 MB per
     * restart. Run past wrap and restore across discarded restart states. */
    graphics = 216u << 20;
    for (u32 seconds = 60; seconds <= 300; seconds += 240) {
        rewind_set_seconds(seconds);
        for (u32 i = 1; i <= 2 * seconds + 10; ++i) {
            tick(i * STEP);
            if (i <= seconds) continue;
            u32 left = (i - seconds) * STEP;
            assert(rewind_checkpoint(left) && rewind_checkpoint(left) <= left);
            assert(retained <= rewind_window_budget(seconds));
        }
        RewindUsage u = rewind_usage();
        assert(u.points == live && u.gpu == graphics * live && u.ram + u.gpu == retained);
        assert(u.estimated_gpu && u.estimated_ram >= RAM);
        u32 wanted = rewind_checkpoint(frame - seconds * STEP);
        rewind_resume(frame - seconds * STEP);
        tick(frame + 1);
        assert(frame == wanted && truncated == frame && gc_mem1[0] == (u8)frame);
        assert(gc_aram[GC_ARAM_SIZE - 1] == (u8)(frame / STEP));
        gc_rewind_barrier();
        assert(!live && !retained && !s_shadow);
    }
    graphics = 18u << 20;
    assert(SetEnvironmentVariableA("DP_REWIND_MB", "64"));
    for (u32 i = 1; i <= 5; ++i) tick(i * STEP);
    assert(live == 1 && retained <= rewind_budget() && !rewind_checkpoint(frame - 1));
    gc_rewind_shutdown();
    assert(!live && !manager && !console_rewind_ops && !s_shadow);
    VirtualFree(gc_mem1, 0, MEM_RELEASE);
    VirtualFree(gc_aram, 0, MEM_RELEASE);
    puts("PASS: default on, explicit off, rolling tiers, scrub restore, disable, budget, shutdown");
    return 0;
}
