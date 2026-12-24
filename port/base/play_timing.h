/* Private to play_stats.c. The console clock can tick faster than the game.
 * A 30 Hz swap on a 144 Hz display normally spans four or five slots. */
static volatile u32 g_tick_hz;
static volatile LONG g_capture, g_skip_tick, g_skip_show;

void play_stats_cadence(u32 hz) { g_tick_hz = hz; }

static u32 game_hz(void)
{
    u32 hz = g_tick_hz;
    return hz ? hz : port_console.tick_hz ? port_console.tick_hz : PS_BAR_FPS;
}

static u64 missed(u64 gap, u32 rate, u32 cadence)
{
    u64 expected = ((u64)rate + cadence - 1u) / cadence;
    u64 slots = (gap * rate + 500000u) / 1000000u;
    return slots > expected ? slots - expected : 0;
}

void play_stats_capture(int active)
{
    if (g_play_stats < 0) { g_capture = g_skip_tick = g_skip_show = 0; return; }
    if (active) {
        InterlockedExchange(&g_capture, 1);
        InterlockedExchange(&g_skip_tick, 1);
        InterlockedExchange(&g_skip_show, 1);
        InterlockedExchange(&g_tick_pending, 0);
    } else InterlockedExchange(&g_capture, 0);
}

int play_stats_capturing(void) { return g_capture || g_skip_tick; }

/* No sample for the capture or the interval crossing its end. Move the
 * origin by that gap so the session fps still covers only measured time. */
static int skip_show(u64 t)
{
    if (!g_capture && !g_skip_show) return 0;
    if (!g_capture && InterlockedExchange(&g_skip_show, 0) && g_frames && t >= g_last) {
        g_first += t - g_last;
        g_last = t;
    }
    g_draw_acc = g_xdraw_acc = 0;
    g_play_by[0] = g_play_by[1] = NULL;
    return 1;
}

static u64 g_wait_from, g_waited; /* the wait for the blank now going on, and the last one's length */

/* A tick that took more than two vertical blanks: the game itself ran slow there, which in-between frames hide from the
 * shown rate (the counter shows the game's rate beside it, host_counter.cpp). One line a second at most; the ones in
 * between are counted into the next. */
static void tick_gap(u64 ticks)
{
    u64 us = us_of(ticks);
    if (us * game_hz() <= 2000000u) return;
    u64 t = now();
    if (g_gap_logged && t - g_gap_logged < g_freq) {
        g_gaps_more++;
        return;
    }
    port_log("tick gap: %.1f ms at vertical blank %u, over 2 blanks (%u more since the last line)\n", (double)us / 1000.0,
             port_vblank_count(), g_gaps_more);
    g_gaps_more = 0;
    g_gap_logged = t;
}

static void finish_tick(u64 ticks, u64 end)
{
    if (!play_stats_capturing()) { /* a loading screen's long tick is kept too, marked: it can still be the stall reported */
        hitch_tick(ticks, g_waited, g_freq, game_hz(), (u64)g_loading_until >= end - ticks || play_stats_loading());
        tick_gap(ticks);
    } else if (!g_capture) InterlockedExchange(&g_skip_tick, 0);
    g_waited = 0;
    hitch_reset();
}

/* Some hosts restart their timing window after an extended UI or Present
 * call. Preserve a stall's evidence before that reset clears the clocks. */
void play_stats_host_gap(void)
{
    if (g_play_stats <= 0 || play_stats_capturing()) return;
    if (g_wait_end) {
        u64 t = now();
        finish_tick(t - g_wait_end, t);
    }
    play_stats_restart();
}
