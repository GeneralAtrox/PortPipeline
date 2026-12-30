/* One carry per stream, initially zero. Save it with the audio state.
 * Reset at a change of simulation rate. The sum after k ticks is exactly
 * floor(k * sample_hz / sim_hz), in sample frames per channel. */
#pragma once
#include <stdint.h>

static inline unsigned port_tick_samples(unsigned sample_hz, unsigned sim_hz, unsigned *carry)
{
    uint64_t total = (uint64_t)sample_hz + *carry;
    if (!sim_hz) return 0;
    *carry = (unsigned)(total % sim_hz);
    return (unsigned)(total / sim_hz);
}
