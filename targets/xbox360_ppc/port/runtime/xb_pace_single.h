/* xb_imports.c, a game that paces itself on the vertical blank (one translation unit with it, after its blank thread).
 *
 * XB_SINGLE_PACER (on by default; =0 both clocks, as before): a game whose vertical blank callback is set (XB_VBLANK_CALLBACK) waits for the blank in
 * its own code. Swap held it a second time, to the kit's own 60 Hz deadline, and the two clocks beat: the render thread slept in Swap across a blank,
 * the game found its last frame still in flight and let a whole blank pass after a frame that took well under 16.7 ms. Here Swap only keeps frames
 * PACE_FLOOR_US apart, for screens the game does not pace. The fixed clock and every game speed but 100% keep Swap's own wait.
 *
 * The play summary counts what a frame took. The game's wait for the blank is then spent in this thread's guest waits and not in Swap, so a frame on
 * the 60 Hz cadence leaves them out; one longer than PACE_FULL_US counts whole, since what its waits waited for was work.
 * Nearest existing: port/base/pace.c pace_next_rate, the deadline this leaves out. */
#include "play_stats.h"
#define PACE_FLOOR_US 8333u
#define PACE_FULL_US 17500u

int xb_pace_single(void)   /* 1: the frame's wait is done and its tick reported */
{
#ifdef XB_VBLANK_CALLBACK
    static int on = -1;
    static __declspec(thread) u64 last;
    u64 now, spent, waited;
    LARGE_INTEGER f;
    if (on < 0) {
        const char *e = getenv("XB_SINGLE_PACER");
        on = !(e && e[0] == '0');
        port_log("pace: Swap leaves the pacing to the game's own blank wait (XB_SINGLE_PACER) %s\n", on ? "on" : "off");
    }
    if (!on || host_fixed_clock() || !s_vblank_device || !rd32(s_vblank_device + XB_VBLANK_CALLBACK) || port_speed_rate() > 1u || port_game_speed() != 100u) {
        last = 0, t_pacer = 0;
        return 0;
    }
    QueryPerformanceFrequency(&f);
    now = host_ticks(1000000u);
    if (last) {
        spent = now - last, waited = (u64)(t_pacer_waited * 1000000 / f.QuadPart);
        if (spent <= PACE_FULL_US) spent -= waited < spent ? waited : spent;
        play_stats_tick((double)spent / 1000.0);
        while (now < last + PACE_FLOOR_US) pace_nap_until(last + PACE_FLOOR_US, 0), now = host_ticks(1000000u);
    }
    last = now, t_pacer = 1, t_pacer_waited = 0;
    host_tick_real();
    return 1;
#else
    return 0;
#endif
}
