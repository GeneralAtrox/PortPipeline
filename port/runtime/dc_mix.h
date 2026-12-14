#ifndef DC_MIX_H
#define DC_MIX_H
#include <math.h>

/* Bend the loudest eighth of the range toward full scale. Use the
 * same gain on both channels to preserve the stereo image, with no
 * look-ahead or added delay. Inputs must still be wide at this point. */
static inline void dc_limit_stereo(float *l, float *r)
{
    float peak = fabsf(*l) > fabsf(*r) ? fabsf(*l) : fabsf(*r);
    if (peak > 28672.0f) {
        float over = peak - 28672.0f;
        float gain = (28672.0f + over / (1.0f + over / 4096.0f)) / peak;
        *l *= gain;
        *r *= gain;
    }
}
#endif
