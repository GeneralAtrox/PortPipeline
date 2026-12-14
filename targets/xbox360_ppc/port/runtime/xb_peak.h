/* PCM16 protection shared by packet voices and the stereo driver. The peak
 * of the available block drives both channels. Ramp attenuation in over
 * 1 ms and recover over 100 ms, retaining gain across block boundaries.
 * Only a transient inside the attack needs the smooth knee at the output. */
#ifndef XB_PEAK_H
#define XB_PEAK_H
#include <math.h>

typedef struct {
    double gain, target, step;
    unsigned remaining;
} PeakRamp;

static PeakRamp peak_ramp(double previous, double peak, unsigned rate)
{
    PeakRamp ramp;
    double target = peak > 0.94 ? 0.94 / peak : 1.0;
    ramp.gain = previous > 0 ? previous : target;
    ramp.target = target;
    ramp.remaining = rate / (target < ramp.gain ? 1000u : 10u);
    ramp.step = (target - ramp.gain) / ramp.remaining;
    return ramp;
}

static double peak_next(PeakRamp *ramp)
{
    if (ramp->remaining) {
        if (--ramp->remaining) ramp->gain += ramp->step;
        else ramp->gain = ramp->target;
    }
    return ramp->gain;
}

/* Unity slope at the knee. Both signs approach 0.99 without a hard edge. */
static double peak_protect(double sample)
{
    double excess = fabs(sample) - 0.94;
    if (excess <= 0) return sample;
    return copysign(0.99 - 0.0025 / (0.05 + excess), sample);
}
#endif
