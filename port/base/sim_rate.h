/* A saved zero-based frame number is the rational phase accumulator.
 * Tick k of the original clock starts at ceil(k * sim / native). */
#pragma once
#include <stdint.h>

static inline unsigned port_sim_subtick(uint64_t tick_index, unsigned own_hz, unsigned sim)
{
    return (unsigned)(tick_index % sim * own_hz % sim) / own_hz;
}

/* One signed remainder per moving quantity, initially zero. Keep it with
 * the quantity in guest/save memory. C division truncates towards zero. */
static inline int32_t port_sim_q16(int32_t velocity, int32_t *carry, unsigned own_hz, unsigned sim)
{
    int64_t total = (int64_t)velocity * own_hz + *carry;
    *carry = (int32_t)(total % sim);
    return (int32_t)(total / sim);
}
