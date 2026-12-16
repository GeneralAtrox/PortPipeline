/* Only the manager fiber owns QPC pacing. Keep the peer wait interruptible.
 * Resume with one normal tick after a long wait instead of a catch-up burst. */
static void idle(void *ctx, NpWaitFor what, u32 waited)
{
    (void)ctx;
    (void)what;
    (void)waited;
    gfx_pump();
    np_wait(np_current(), 2);
}

static void resume_pace(void)
{
    LARGE_INTEGER now;
    if (fixed || !due.QuadPart) return;
    QueryPerformanceCounter(&now);
    if (now.QuadPart - due.QuadPart > hz.QuadPart / 20)
        due.QuadPart = now.QuadPart + hz.QuadPart / PORT_VBLANK_HZ;
}

static void pace(void)
{
    if (fixed) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!due.QuadPart || now.QuadPart - due.QuadPart > hz.QuadPart / 20) due = now;
    /* host_ticks is virtual in a room. Pace against QPC, charging only
     * the real sleep to the same wait counters as an offline blank. */
    while (due.QuadPart > now.QuadPart) {
        u64 us = (u64)((due.QuadPart - now.QuadPart) * 1000000 / hz.QuadPart);
        if (!us) break;
        u64 pt = prof_begin(PROF_WAIT);
        play_stats_idle(1);
        pace_sleep_us(min(us, 4000u));
        play_stats_idle(0);
        prof_end(pt);
        gfx_pump();
        QueryPerformanceCounter(&now);
    }
    due.QuadPart += hz.QuadPart / PORT_VBLANK_HZ;
}
