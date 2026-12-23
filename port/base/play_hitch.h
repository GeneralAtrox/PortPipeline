/* Per-thread phase clocks. A display or audio worker cannot charge its
 * elapsed time to the game thread. Reuse existing counter pairs where possible. */
#ifndef PLAY_HITCH_H
#define PLAY_HITCH_H
#include "base.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { HT_PRESENT, HT_AUDIO, HT_INPUT, HT_FILE, HT_GPU, HT_COUNT };
#if defined(PVR_GPU_REPLAY) || defined(XBP_GPU_REPLAY)
#define hitch_add(which, ticks) ((void)0)
#else
extern __declspec(thread) u64 hitch_ticks[HT_COUNT];
static inline void hitch_add(int which, u64 ticks) { hitch_ticks[which] += ticks; }
#endif
u64 hitch_begin(void);
void hitch_end(int which, u64 start);
void hitch_report(u64 us, u64 hz);
void hitch_reset(void);
void hitch_draw(u64 ticks);
#ifdef __cplusplus
}
#endif
#endif
