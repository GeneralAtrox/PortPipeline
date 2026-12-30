/* The host parses the clock before workers start. Never mutate the kit identity. */
#pragma once
#include "rate_options.h"
#include "audio_rate.h"
#include "sim_rate.h"

static inline unsigned xb_target_hz(void) { return port_sim_hz(); }
static inline double xb_target_dt(void) { return 1.0 / xb_target_hz(); }
static inline unsigned xb_sim_hz(void) { return xb_target_hz(); }
static inline double xb_sim_dt(void) { return xb_target_dt(); }
static inline float xb_sim_scale(unsigned native) { return (float)native / (float)xb_sim_hz(); }
static inline unsigned xb_sim_subtick(unsigned native)
{
    return port_sim_subtick(port_vblank_count(), native, xb_sim_hz());
}
static inline int xb_high_rate(void)
{
    unsigned native = port_console.sim_rates ? port_console.sim_rates()[0] : port_console.tick_hz;
    return port_rates.sim_hz > native;
}
static inline unsigned xb_sim_interval(unsigned interval)
{
    /* Preserve the immediate flag and every interval other than TWO. */
    return xb_high_rate() && (interval & 0x7fffffffu) == 2u ? interval - 1u : interval;
}
static inline unsigned xb_tick_samples(unsigned rate, unsigned *carry)
{
    return port_tick_samples(rate, xb_target_hz(), carry);
}

/* QPC can exceed 32 bits for a 256-frame audio buffer. Keep one remainder
 * per interrupt stream, separate from the Swap and mixer clocks. */
static inline u64 xb_period(u64 units, unsigned hz, unsigned *carry)
{
    u64 sum = units + *carry;
    *carry = (unsigned)(sum % hz);
    return sum / hz;
}
