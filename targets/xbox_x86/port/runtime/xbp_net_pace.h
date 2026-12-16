/* Only the wall clock can be used to wait. host_ticks and pace_nap_until
 * both change the virtual clock included in the lockstep hash. */
#include "console.h"
static s64 deadline, earliest;
static u64 last_slot;

static void wait_slots(u64 slot, u32 blanks)
{
    static LARGE_INTEGER hz;
    static s64 previous, start, minimum;
    static u64 first;
    LARGE_INTEGER now;
    if (!hz.QuadPart) QueryPerformanceFrequency(&hz);
    s64 rate = port_console.tick_hz;
    /* Polling loops and guest sleeps can cross a vblank before the
     * swap. Pace the actual advance, not just the number of swaps. */
    if (slot && last_slot && slot > last_slot && slot - last_slot > blanks)
        blanks = (u32)(slot - last_slot);
    last_slot = slot;
    deadline += hz.QuadPart * blanks;
    s64 due = deadline > earliest ? deadline : earliest;
    for (;;) {
        QueryPerformanceCounter(&now);
        s64 left = due - now.QuadPart * rate;
        if (left <= 0) {
            /* Keep the absolute cadence through timer jitter, with at
             * most 1 ms of adjustment per frame. A stall beyond half a
             * vblank starts a fresh interval with no catch-up credit. */
            s64 at = now.QuadPart * rate;
            if (at - deadline > hz.QuadPart / 2) deadline = at;
            earliest = at + hz.QuadPart - hz.QuadPart * rate / 1000;
            break;
        }
        s64 us = left * 1000000 / (rate * hz.QuadPart);
        if (us > 500) pace_sleep_us((u64)us - 500u);
        else SwitchToThread();
    }
    if (!realtime || !slot) return;
    if (previous && (!minimum || now.QuadPart - previous < minimum)) minimum = now.QuadPart - previous;
    previous = now.QuadPart;
    if (!(xbp_frame_number() % 120u)) {
        double ms = 1000.0 / (double)hz.QuadPart;
        if (start) port_log("xbox pace: frame=%u guest_ms=%.3f wall_ms=%.3f min_ms=%.3f\n",
                            xbp_frame_number(), (double)(slot - first) * 1000.0 / (double)rate,
                            (double)(previous - start) * ms, (double)minimum * ms);
        start = previous;
        first = slot;
        minimum = 0;
    }
}

static u64 virtual_slot(void) { return *host_virt_ptr() / (VIRT_HZ / port_console.tick_hz); }

void xbp_net_pace(u32 blanks)
{
    /* pace_swap calls before host_virt_to_tick. The windowless test
     * calls from xbp_net_poll immediately after that same rounding. */
    u64 slot = room ? virtual_slot() + (g_gfx.headless ? 0u : 1u) : 0;
    wait_slots(slot, blanks);
}

static void pace_headless(void)
{
    /* Headless tests normally run unthrottled. Guests wait for
     * host decisions in np_tick. A second pacer there compounds jitter. */
    if (g_gfx.headless && (!scripted || realtime) && room && np_is_host(room) &&
        xbp_frame_number() && !xbp_state_loading) xbp_net_pace(1);
}
