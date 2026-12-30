/* The game's tick rate: see dc_rate.h. */
#include "audio_rate.h"
#include "rate_options.h"
#include "platform.h"
#include "port.h"
#include "dc_rate.h"
#include "rewind_preview.h"
#include "play_stats.h"
#include "prof.h"

#include "sim_rate.h"

/* Wall time is never part of a snapshot. A late or rewound run rebases. */
static u64 deadline;
static unsigned period_carry;

static unsigned g_hz, g_own; /* the rate, and the game's own */
#include "dc_rewind_region.h" /* which pass of a tick this is goes back with the guest */
static unsigned g_count = 1u, g_pass, g_carry, g_tick;

int dc_rate_start(const DcNativeC *n)
{
    const char *legacy = host_arg("--tick-hz");
    unsigned want = port_rates.sim_hz ? port_sim_hz() : legacy ? port_parse_hz(legacy) : n->hz;
    int ok = want == n->hz && (!legacy || want);
    for (int i = 0; i < DC_NATIVE_C_CHOICES; i++) ok |= want && n->choices[i] == want;
    /* The base clock advances once per DC interrupt, not once per Kamui
     * pass. Netplay gets the selected game rate separately in NpConfig. */
    port_rates.sim_hz = 0;
    if (!ok && !(want == PORT_VBLANK_HZ && !n->hz)) {
        port_log("dc_rate: unsupported --sim-hz or --tick-hz for this package\n");
        return 0;
    }
    g_own = n->native_hz ? n->native_hz : n->hz;
    g_hz = g_own;
    if (g_own) g_hz = want;
    g_count = 1u;
    g_pass = g_carry = g_tick = period_carry = 0;
    deadline = 0;
    if (g_hz) port_log("dc_rate: %u ticks a second\n", g_hz);
    return 1;
}

/* Peek with a private carry. Only the last pass of a guest frame commits
 * it, so all readers see the same denominator, even after a rewind. */
static unsigned steps_of(unsigned count, unsigned *carry)
{
    if (g_hz == g_own) return 1;
    unsigned whole = count / PORT_VBLANK_HZ;
    unsigned n = port_tick_samples(g_hz * (count % PORT_VBLANK_HZ), PORT_VBLANK_HZ, carry);
    u64 steps = (u64)whole * g_hz + n;
    return steps > 0xffffffffu ? 0xffffffffu : steps ? (unsigned)steps : 1u;
}

static unsigned due(unsigned k, unsigned count, unsigned steps)
{
    if (steps >= count && k) return 1u + (unsigned)((u64)(k - 1u) * count / steps);
    return (unsigned)(((u64)k * count + steps - 1u) / steps);
}

unsigned dc_rate_hz(void) { return g_hz; }
unsigned dc_rate_own_hz(void) { return g_own ? g_own : PORT_VBLANK_HZ; }
float dc_rate_scale(void) { return g_hz ? (float)g_own / (float)g_hz : 1.0f; }
unsigned dc_rate_subtick(void) { return g_hz ? port_sim_subtick(g_tick, g_own, g_hz) : 0; }
int32_t dc_rate_q16_step(int32_t velocity, int32_t *carry)
{
    return g_hz ? port_sim_q16(velocity, carry, g_own, g_hz) : velocity;
}
unsigned dc_rate_steps(void)
{
    unsigned carry = g_carry;
    return steps_of(g_count, &carry);
}
int dc_rate_between(void) { return g_pass != 0u; }

unsigned dc_rate_blanks(unsigned count)
{
    unsigned carry = g_carry;
    unsigned blanks = count / steps_of(count, &carry);
    return blanks ? blanks : 1u;
}

void dc_rate_count(unsigned count)
{
    if (!count) count = 1u;
    if (count != g_count) g_pass = 0;
    g_count = count;
}

unsigned dc_rate_flip(unsigned count)
{
    unsigned carry = g_carry;
    if (!count) return 0;
    dc_rate_count(count);
    unsigned steps = steps_of(g_count, &carry);
    unsigned blanks = due(g_pass + 1u, count, steps) - due(g_pass, count, steps);
    if (g_hz > g_own && ++g_tick == g_hz) g_tick = 0;
    if (++g_pass == steps) {
        g_carry = carry;
        g_pass = 0;
    }
    return blanks;
}

void dc_rate_space(void)
{
    if (g_hz <= g_own) return;
    if (host_fixed_clock() || g_scrub_replaying || port_speed_rate() != 1u || port_game_speed() != 100u) {
        deadline = 0;
        return;
    }
    u64 now = host_ticks(1000000u);
    if (!deadline || now > deadline + 2000000u / g_hz || deadline > now + 2000000u / g_hz)
        deadline = now, period_carry = 0;
    deadline += port_tick_samples(1000000u, g_hz, &period_carry);
    if (now >= deadline) return;
    u64 pt = prof_begin(PROF_WAIT);
    play_stats_idle(1);
    do pace_nap_until(deadline, 0); while (host_ticks(1000000u) < deadline);
    play_stats_idle(0);
    prof_end(pt);
}
