/* The play summary's long ticks and draws (play_hitch.h). Nearest existing: perf.c splits timers
 * by shown frame across threads, which cannot attribute a game-thread stall. */
#include <windows.h>
#include <string.h>
#include "frame_diag.h"
#include "play_hitch.h"
#include "play_stats.h"

__declspec(thread) u64 hitch_in_ticks[HI_COUNT];
static __declspec(thread) u64 t_draw_input[HI_COUNT];
__declspec(thread) u64 hitch_ticks[HT_COUNT];
__declspec(thread) u32 hitch_calls[HT_COUNT];
static __declspec(thread) u64 t_draw_ticks[HT_COUNT]; /* the clocks when this thread's draw began */
static __declspec(thread) u32 t_draw_calls[HT_COUNT];
static HitchLog g_log;    /* recent: a ring here, put in order by hitch_snapshot */
static SRWLOCK g_lock = SRWLOCK_INIT;
static volatile LONG g_disc;
static u64 g_start;

static const char *const names[HT_COUNT + 1] = {"present", "audio", "input", "file I/O", "gpu_draw", "gfx_lock",
                                                "shader_compile", "tex_upload", "readback", "host_ui", "state_io", "cpu_other"};

const char *hitch_name(int which) { return names[which >= 0 && which <= HT_COUNT ? which : HT_COUNT]; }

u64 hitch_begin(void)
{
    LARGE_INTEGER t;
    if (g_play_stats <= 0) return 0;
    QueryPerformanceCounter(&t);
    return (u64)t.QuadPart;
}

void hitch_end(int which, u64 start)
{
    LARGE_INTEGER t;
    if (!start) return;
    QueryPerformanceCounter(&t);
    hitch_add(which, (u64)t.QuadPart - start);
}

/* Subclocks share one HT_INPUT call per top-level phase. */
void hitch_input_end(int sub, u64 start)
{
    LARGE_INTEGER t;
    if (!start) return;
    QueryPerformanceCounter(&t);
    u64 elapsed = (u64)t.QuadPart - start;
    hitch_in_ticks[sub] += elapsed;
    hitch_ticks[HT_INPUT] += elapsed;
}

void hitch_reset(void)
{
    memset(hitch_in_ticks, 0, sizeof hitch_in_ticks);
    memset(hitch_ticks, 0, sizeof hitch_ticks);
    memset(hitch_calls, 0, sizeof hitch_calls);
}

void hitch_disc(u32 bytes) { InterlockedExchangeAdd(&g_disc, (LONG)bytes); }

u32 hitch_other_us(const HitchRecord *r)
{
    u64 known = r->wait_us;
    for (int i = 0; i < HT_COUNT; i++) known += r->part_us[i];
    return known < r->us ? r->us - (u32)known : 0;
}

int hitch_top(const HitchRecord *r)
{
    u32 most = hitch_other_us(r);
    int top = HT_COUNT;
    for (int i = 0; i < HT_COUNT; i++)
        if (r->part_us[i] > most) most = r->part_us[i], top = i;
    return top;
}

static u32 to_us(u64 ticks, u64 hz)
{
    u64 us = (u64)((double)ticks * 1e6 / (double)hz);
    return us < 0xffffffffu ? (u32)us : 0xffffffffu;
}

/* Among the worst, largest first: the smallest falls out. */
static void keep(HitchRecord *list, u32 *n, u32 cap, const HitchRecord *r)
{
    u32 at = *n;
    if (at == cap && list[cap - 1].us >= r->us) return;
    if (at < cap) (*n)++;
    else at = cap - 1;
    for (; at && list[at - 1].us < r->us; at--) list[at] = list[at - 1];
    list[at] = *r;
}

static void record(HitchRecord *r)
{
    SoundSnapshot sound;
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t), QueryPerformanceFrequency(&f);
    audio_out_snapshot(&sound);
    r->vblank = port_vblank_count();
    r->gaps = (u32)sound.gaps;
    AcquireSRWLockExclusive(&g_lock);
    if (!g_start) g_start = (u64)t.QuadPart;
    r->wall_ms = (u32)(((u64)t.QuadPart - g_start) * 1000u / (u64)f.QuadPart);
    if (r->draw) keep(g_log.draws, &g_log.draw_n, HITCH_DRAWS, r);
    else keep(g_log.ticks, &g_log.tick_n, HITCH_TICKS, r);
    g_log.recent[g_log.seen++ % HITCH_RECENT] = *r;
    ReleaseSRWLockExclusive(&g_lock);
}

void hitch_draw_begin(void)
{
    memcpy(t_draw_input, hitch_in_ticks, sizeof t_draw_input);
    memcpy(t_draw_ticks, hitch_ticks, sizeof t_draw_ticks);
    memcpy(t_draw_calls, hitch_calls, sizeof t_draw_calls);
}

/* A slow renderer span may already include its flip, context waits, shaders and textures. Charge only the uncovered part
 * to rendering. */
void hitch_draw(u64 ticks, u64 hz, int charge)
{
    HitchRecord r = {0};
    u64 part[HT_COUNT], known = 0;
    for (int i = 0; i < HT_COUNT; i++) { /* clocks started again inside the draw (a tick ended in it) count from there */
        part[i] = hitch_ticks[i] - (hitch_ticks[i] >= t_draw_ticks[i] ? t_draw_ticks[i] : 0);
        r.calls[i] = hitch_calls[i] - (hitch_calls[i] >= t_draw_calls[i] ? t_draw_calls[i] : 0);
        known += part[i];
    }
    if (charge && ticks > known) hitch_add(HT_GPU, ticks - known), part[HT_GPU] += ticks - known;
    r.us = to_us(ticks, hz);
    if (r.us < HITCH_MIN_US) return;
    for (int i = 0; i < HT_COUNT; i++) r.part_us[i] = to_us(part[i], hz);
    for (int i = 0; i < HI_COUNT; i++) {
        u64 t = hitch_in_ticks[i];
        r.input_us[i] = to_us(t >= t_draw_input[i] ? t - t_draw_input[i] : t, hz);
    }
    r.draw = 1, r.loading = play_stats_loading() != 0;
    record(&r);
}

/* The tick hooks already measure elapsed time. Only the slow path converts
 * the timers or formats a message. Uninstrumented time includes descheduling.
 * A driver call inside another phase can overlap it, so show all counters. */
void hitch_tick(u64 ticks, u64 waited, u64 hz, u32 game_hz, int loading)
{
    static const u32 upto[HITCH_BANDS - 1] = {16700, 25000, 50000, 100000, 250000, 1000000};
    HitchRecord r = {0};
    int band = 0;
    LONG disc = g_disc ? InterlockedExchange(&g_disc, 0) : 0;
    if (!ticks) return;
    if (!g_start) {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        g_start = (u64)t.QuadPart - ticks;
    }
    r.us = to_us(ticks, hz);
    while (band < HITCH_BANDS - 1 && r.us > upto[band]) band++;
    g_log.bands[band]++;
    g_log.ticks_ms += r.us / 1000.0;
    for (int i = 0; i < HT_COUNT; i++)
        if (hitch_ticks[i]) g_log.total_ms[i] += (double)hitch_ticks[i] * 1000.0 / (double)hz;
    for (int i = 0; i < HI_COUNT; i++)
        if (hitch_in_ticks[i]) g_log.input_total_ms[i] += (double)hitch_in_ticks[i] * 1000.0 / (double)hz;
    if (r.us < HITCH_MIN_US || (u64)r.us * game_hz < 1500000u) return;
    for (int i = 0; i < HI_COUNT; i++) r.input_us[i] = to_us(hitch_in_ticks[i], hz);
    r.wait_us = to_us(waited, hz);
    r.loading = loading != 0;
    r.disc_bytes = (u32)disc;
    for (int i = 0; i < HT_COUNT; i++) r.part_us[i] = to_us(hitch_ticks[i], hz), r.calls[i] = hitch_calls[i];
    record(&r);
    if (r.us <= 100000u || (loading && r.us < 1000000u)) return;
    const u32 *p = r.part_us, *in = r.input_us;
    char detail[192] = "";
    if (p[HT_INPUT] >= 1000)
        snprintf(detail, sizeof detail, " (poll %.2f, events %.2f, scan %.2f, pads %.2f, session %.2f, gamelog %.2f, rumble %.2f)",
                 in[HI_POLL] / 1000.0, in[HI_EVENTS] / 1000.0, in[HI_SCAN] / 1000.0, in[HI_PADS] / 1000.0,
                 in[HI_SESSION] / 1000.0, in[HI_GAMELOG] / 1000.0, in[HI_RUMBLE] / 1000.0);
    port_log("long tick: vblank %u %.2f ms, largest %s, CPU/other %.2f, present %.2f, audio %.2f, input %.2f%s, file I/O %.2f, "
             "GPU/draw/lock %.2f ms (lock %.2f, shader %.2f, texture %.2f, readback %.2f), window %.2f, state %.2f, wait %.2f, "
             "disc %u bytes%s\n", r.vblank, r.us / 1000.0, hitch_name(hitch_top(&r)), hitch_other_us(&r) / 1000.0,
             p[HT_PRESENT] / 1000.0, p[HT_AUDIO] / 1000.0, p[HT_INPUT] / 1000.0, detail, p[HT_FILE] / 1000.0,
             ((double)p[HT_GPU] + p[HT_GFX_LOCK] + p[HT_SHADER] + p[HT_TEX_UPLOAD] + p[HT_READBACK]) / 1000.0,
             p[HT_GFX_LOCK] / 1000.0, p[HT_SHADER] / 1000.0, p[HT_TEX_UPLOAD] / 1000.0, p[HT_READBACK] / 1000.0,
             p[HT_HOST_UI] / 1000.0, p[HT_STATE_IO] / 1000.0, r.wait_us / 1000.0, r.disc_bytes, loading ? ", loading" : "");
}

void hitch_snapshot(HitchLog *out)
{
    AcquireSRWLockShared(&g_lock);
    *out = g_log;
    out->recent_n = g_log.seen < HITCH_RECENT ? g_log.seen : HITCH_RECENT;
    for (u32 i = 0; i < out->recent_n; i++) out->recent[i] = g_log.recent[(g_log.seen - out->recent_n + i) % HITCH_RECENT];
    ReleaseSRWLockShared(&g_lock);
}
