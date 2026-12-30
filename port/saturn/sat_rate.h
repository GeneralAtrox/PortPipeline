/* QPC ticks can exceed 32 bits. The phase is always less than hz. */
#pragma once
#include "audio_rate.h"
#include "sim_rate.h"
unsigned sat_sim_hz(void);
unsigned sat_native_hz(void);
unsigned sat_sim_subtick(void);
static inline float sat_sim_scale(void) { return (float)sat_native_hz() / (float)sat_sim_hz(); }
static inline int32_t sat_sim_q16_step(int32_t velocity, int32_t *carry)
{
    return port_sim_q16(velocity, carry, sat_native_hz(), sat_sim_hz());
}
static inline unsigned sat_min_game_us(unsigned hz)
{
    return hz <= 50u ? 5000u : 250000u / hz;
}

static inline long long sat_rate_step(long long freq, unsigned hz, unsigned *phase)
{
    long long ticks = freq + *phase;
    *phase = (unsigned)(ticks % hz);
    return ticks / hz;
}
