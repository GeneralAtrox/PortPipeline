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

static void finish_tick(u64 ticks, u64 end)
{
    if (!play_stats_capturing()) {
        if (ticks > g_freq / 10u && (u64)g_loading_until < end - ticks && !play_stats_loading())
            hitch_report(us_of(ticks), g_freq);
        tick_gap(ticks);
    } else if (!g_capture) InterlockedExchange(&g_skip_tick, 0);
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
