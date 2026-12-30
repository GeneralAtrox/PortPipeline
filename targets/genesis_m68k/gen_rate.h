/* The field index, already part of gen_state, determines all phases. */
#pragma once
#include "../../port/base/sim_rate.h"

unsigned gen_native_hz(void);
unsigned gen_sim_hz(void);
unsigned gen_sim_subtick(void);
int32_t gen_sim_q16_frac(void); /* this field's share of one native tick */
static inline float gen_sim_scale(void) { return (float)gen_native_hz() / (float)gen_sim_hz(); }
static inline int32_t gen_sim_q16_step(int32_t velocity, int32_t *carry)
{
    return port_sim_q16(velocity, carry, gen_native_hz(), gen_sim_hz());
}
