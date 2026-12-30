#ifndef GC_SIM_H
#define GC_SIM_H
#include "gc.h"

/* The caller skips its second VI wait above 30. Use subtick, never
 * frame % steps: the length of a native interval can vary at 144 Hz. */
u32 gc_sim_hz(void);
u32 gc_sim_steps(void);   /* ticks in the current 30 Hz interval */
f32 gc_sim_scale(void);   /* continuous time per tick in units of 1/30 s */
u32 gc_sim_subtick(void);
u32 gc_sim_vi_hz(void);

/* Native hardware uses the NTSC grid. Explicit higher rates use the
 * requested Hz exactly. Split whole seconds to bound products. */
static inline u64 gc_vi_edge(u64 n, u32 hz)
{
    if (hz == 30u) return n * ((u64)GC_TB_HZ * 1001u / 60000u);
    return n / hz * GC_TB_HZ + n % hz * GC_TB_HZ / hz;
}

static inline u64 gc_vi_frame(u64 tb, u32 hz)
{
    if (hz == 30u) return tb / ((u64)GC_TB_HZ * 1001u / 60000u);
    return tb / GC_TB_HZ * hz + ((tb % GC_TB_HZ + 1u) * hz - 1u) / GC_TB_HZ;
}

int gc_sim_option(const char *arg, const char *value); /* --sim-hz N: 2 if taken, 0 if not ours, -1 if refused */
#endif
