/* In-between frames on a thread of their own (--present-thread off: none). The game's thread hands over a finished scene
 * and goes on with its next tick; this one draws it at each moment --fps asks for and shows it. No game code runs here.
 *
 * The protocol is port/runtime/frame_thread.c's: the device context is shared under gfx_lock, this thread gives way when
 * the game's wants it, and its Present waits for the GPU holding no lock (base/present_defer.c). gfx_lock stays off until
 * the first scene is handed over, so a headless, fixed-clock, scripted or replayed run never takes it.
 *
 * At an XFB copy the game's thread holds this one (gx_present_hold) before it touches the frame target or lets an older
 * scene go, and lets it start (gx_present_go) once the tick's end is done with that target. The game's own frames, when a
 * tick is not blended, go through gx_present_show, which takes the lock.
 *
 * The moments: a whole number of them to a tick (30 a second at --fps 120) are alpha 1/4, 2/4, 3/4 and 1, the first as
 * soon as the scene is ready; otherwise they come every 1/fps s through ticks, each with the alpha of its time. The
 * ticks' clock is smoothed, so a copy a little early or late does not move them.
 *
 * Nearest existing: port/runtime/frame_thread.c - it calls the Dreamcast's renderer, movies and scene dump by name, so it
 * cannot be linked here; port/base/present_cpu.c - whole frames from a processor's buffer, nothing drawn between them. */
#include <windows.h>
#include <string.h>
#include "gc_gx_interp.h"
#include "base.h"
#include "host.h"
#include "play_stats.h"

#ifndef GC_GPU_REPLAY
#define UNCAPPED_FPS 240u /* --fps 0: as many as the display takes, up to this */
#define STUCK_US 1000000  /* nothing shown for this long: present_show's own way out of a lost latency count */

typedef struct Moment {
    s64 at; /* when it should be shown, microseconds */
    f32 alpha;
    u32 step;
    int last;
} Moment;

static int s_live, s_off, s_up; /* s_up: 1, or -1: tried and there is none */
static int s_handed;            /* the game's thread: this tick's scene is this thread's to show, once let go */
static HANDLE s_wake;
static volatile LONG s_go;   /* there is a moment left to show */
static SRWLOCK s_reading = SRWLOCK_INIT; /* this thread reads the scene, or makes its command list */
/* Written by the game's thread while this one is held, else by this one: under s_reading, or gfx_lock with s_go checked */
static const GxScene *s_scene;
static LONG s_turn; /* counts scenes */
static int s_built; /* its command list: 1 made, -1 it cannot be, so the frame target is shown as it is */
static u32 s_steps, s_step; /* moments in the tick, 0 if not a whole number; the last one shown */
static double s_period, s_gap; /* microseconds: a tick, and between two moments */
static s64 s_from, s_first, s_next, s_lead, s_cost, s_shown_at;
static u32 s_ticks, s_moments, s_skipped, s_cut;
static s64 s_held, s_line_at;

static s64 now_us(void)
{
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return t.QuadPart / f.QuadPart * 1000000 + t.QuadPart % f.QuadPart * 1000000 / f.QuadPart;
}

int gx_present_option(const char *arg, const char *value)
{
    if (strcmp(arg, "--present-thread")) return 0;
    s_off = !strcmp(value, "off");
    return 2;
}

void gx_present_allow(int live) { s_live = live; }

/* Under s_reading: the next moment to show at time t. One missed by a whole gap is left out. */
static Moment next_moment(s64 t)
{
    Moment m = {0};
    if (s_steps) {
        double since = (double)(t - s_first) / s_gap;
        u32 due = since > 0 ? (since < s_steps ? (u32)since + 1u : s_steps) : 1u;
        m.step = s_step + 1u > due ? s_step + 1u : due;
        if (m.step > s_steps) m.step = s_steps;
        m.at = s_first + (s64)((double)(m.step - 1u) * s_gap);
        m.last = m.step == s_steps;
        m.alpha = m.last ? 1.0f : (f32)m.step / (f32)s_steps;
        return m;
    }
    m.at = t > s_next + (s64)s_gap || s_next > t + (s64)(2.0 * s_gap) ? t : s_next;
    double a = ((double)(m.at - s_first) + s_gap) / s_period;
    m.step = s_step + 1u;
    m.last = a >= 1.0;
    m.alpha = m.last ? 1.0f : a > 0 ? (f32)a : 0.0f;
    return m;
}

/* This thread, holding no lock: 1 and the next moment if there is one. The scene's command list is made here. */
static int take(Moment *m, LONG *turn)
{
    int ok = 0;
    AcquireSRWLockExclusive(&s_reading); /* never with gfx_lock held or taken inside: gx_present_hold may wait here holding that */
    if (s_go) {
        if (!s_built) {
            s_built = gx_blend_build(s_scene) ? 1 : -1;
            s_lead += (now_us() - s_from + 1000 - s_lead) / 8; /* how long after the copy the first can be ready */
            if (s_lead < 0) s_lead = 0;
        }
        *m = next_moment(now_us());
        *turn = s_turn;
        ok = 1;
    }
    ReleaseSRWLockExclusive(&s_reading);
    return ok;
}

/* Holding gfx_lock: draws and shows one moment. 2: the display takes no frame now. */
static int show(const Moment *m, LONG turn)
{
    ID3D11RenderTargetView *rtv = NULL;
    ID3D11DepthStencilView *dsv = NULL;
    s64 t = now_us();
    if (!s_go || s_turn != turn) return 0;
    if (s_scene->rt != g_gfx.draw_rtv) { /* the window changed: the next tick's scene is for the new target */
        InterlockedExchange(&s_go, 0);
        return 0;
    }
    if (!gfx_can_show() && t - s_shown_at < STUCK_US) return 2;
    if (s_built > 0) gx_blend_draw(m->alpha);
    /* A panel drawn over the back buffer (base/rewind_live.cpp) leaves no target bound, in the middle of the game's draws */
    ID3D11DeviceContext_OMGetRenderTargets(g_gfx.ctx, 1, &rtv, &dsv);
    present_show();
    ID3D11DeviceContext_OMSetRenderTargets(g_gfx.ctx, 1, &rtv, dsv);
    if (rtv) ID3D11RenderTargetView_Release(rtv);
    if (dsv) ID3D11DepthStencilView_Release(dsv);
    if (!present_defer_due()) play_stats_shown(); /* else present_defer_finish counts it */
    s_moments++;
    if (s_steps) s_skipped += m->step - s_step - 1u;
    s_step = m->step, s_next = m->at + (s64)s_gap, s_shown_at = now_us();
    s_cost += (s_shown_at - t - s_cost) / 8;
    if (m->last || s_built < 0) InterlockedExchange(&s_go, 0);
    return 1;
}

/* A high-resolution sleep to about half a millisecond early; the rest spins */
static void nap(s64 until, LONG turn)
{
    s64 left = until - now_us();
    if (left > 600) pace_sleep_us((u64)left - 500u);
    while (now_us() < until && s_go && s_turn == turn) YieldProcessor();
}

/* Every 5 s, beside gfx's own lines */
static void line(void)
{
    s64 t = now_us();
    if (!s_line_at) s_line_at = t;
    if (t - s_line_at < 5000000) return;
    double secs = (double)(t - s_line_at) / 1e6;
    port_log("gx in-between: the thread held the device context %.1f ms in those %.1f s\n", (double)s_held / 1000.0, secs);
    present_defer_line(secs);
    s_held = 0, s_line_at = t;
}

static DWORD WINAPI present_thread(void *arg)
{
    (void)arg;
    gfx_lock_present_thread();
    present_defer_arm();
    for (;;) {
        Moment m = {0};
        LONG turn = 0;
        if (gfx_present_pending()) { /* a Present that would have waited (base/present.c): again, no lock held between */
            if (gfx_lock_wanted() || gfx_present_retry()) pace_sleep_us(250u);
            continue;
        }
        if (!take(&m, &turn)) {
            WaitForSingleObject(s_wake, 50);
            continue;
        }
        if (now_us() + s_cost < m.at) {
            nap(m.at - s_cost, turn);
            continue;
        }
        if (gfx_lock_wanted()) {
            SwitchToThread(); /* not the tick: this thread gives way */
            continue;
        }
        gfx_lock();
        s64 t = now_us();
        int what = show(&m, turn);
        s_held += now_us() - t;
        gfx_unlock();
        present_defer_finish();
        if (what == 2) gfx_show_wait();
        line();
    }
}

/* The game's thread at an XFB copy, holding no lock: gfx_lock starts to count here */
static int start(void)
{
    HANDLE t;
    if (s_up) return s_up == 1;
    s_up = -1;
    s_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (s_wake) gfx_lock_on();
    t = s_wake ? CreateThread(NULL, 0, present_thread, NULL, 0, NULL) : NULL;
    if (!t) {
        port_log("gx: no thread for in-between frames; the tick draws them\n");
        return 0;
    }
    SetThreadPriority(t, THREAD_PRIORITY_ABOVE_NORMAL);
    CloseHandle(t);
    s_up = 1;
    gfx_present_nowait(gfx_present_nowait_wanted() ? 2 : 0); /* a Present never waits for the display holding gfx_lock */
    port_log("gx: in-between frames on a thread of their own (--present-thread off: the tick draws them)\n");
    return 1;
}

static double tick_us(void)
{
    u32 pct = port_game_speed_paced();
    return gc_cadence() * (1001.0 * 1000000.0 / 60000.0) * 100.0 / (pct ? pct : 100u);
}

static u32 rate(void) { return gx_interp_fps() ? gx_interp_fps() : UNCAPPED_FPS; }

/* Starts the thread the first time it could show something: a live window, and a rate that fits a moment into a tick */
int gx_present_room(void)
{
    if (!s_live || s_off || !g_gfx.swap || g_gfx.headless || host_fixed_clock()) return 0;
    return rate() * tick_us() >= 1.5e6 && start();
}

/* When it returns this thread uses neither the frame target nor a scene, and will not until gx_present_go */
void gx_present_hold(void)
{
    if (s_up != 1) return;
    if (InterlockedExchange(&s_go, 0)) s_cut++;
    AcquireSRWLockExclusive(&s_reading); /* a list being made */
    ReleaseSRWLockExclusive(&s_reading);
    gfx_lock(); /* a moment being drawn */
    gfx_unlock();
}

int gx_present_hand(void)
{
    s64 t = now_us(), late;
    if (!gx_present_room()) return 0;
    double period = tick_us();
    late = t - s_from - (s64)period;
    if (period != s_period || late > (s64)period / 2 || late < -(s64)period / 2) s_from = t;
    else s_from += (s64)period + late / 8;
    s_period = period;
    return s_handed = 1;
}

int gx_present_handed(void) { return s_handed; }

void gx_present_go(void)
{
    if (!s_handed) return;
    s_handed = 0;
    GxScene *s = gx_interp_last();
    if (!s) { /* the display targets were made again since: the tick's own frame */
        gx_present_show();
        play_stats_shown();
        return;
    }
    gx_blend_aim(s); /* the window's events have run: the frame target as it is now */
    double n = rate() * s_period / 1e6, most;
    u32 whole = (u32)(n + 0.5);
    s_steps = n - whole < 0.05 && n - whole > -0.05 ? whole : 0u;
    s_gap = s_steps ? s_period / s_steps : 1e6 / rate();
    most = s_gap * 0.75; /* room for the last one before the next copy */
    s_first = s_from + ((double)s_lead < most ? s_lead : (s64)most);
    s_scene = s, s_built = 0, s_step = 0;
    s_turn++, s_ticks++;
    InterlockedExchange(&s_go, 1);
    SetEvent(s_wake);
}

/* The game's thread, its own frame: the window's events run after the lock is let go (gfx_batch) */
void gx_present_show(void)
{
    if (s_up != 1) {
        present_show();
        return;
    }
    gfx_batch(1);
    present_show();
    gfx_batch(0);
    if (gfx_present_pending()) SetEvent(s_wake);
}

void gx_present_report(void)
{
    if (s_ticks)
        port_log("gx in-between: %u ticks shown by the thread at %u moments; %u moments left out as late, %u ticks ended before their last\n",
                 s_ticks, s_moments, s_skipped, s_cut);
}
#endif
