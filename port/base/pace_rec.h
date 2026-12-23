/* The pace check's recorder (pace_rec.c): one CSV row per game tick with the game's own clock words and the main 3D
 * scene's camera, off by default (--pace-record FILE, --pace-watch ADDR:TYPE[,..]). tools/pace_compare.py reads it. */
#ifndef PORT_PACE_REC_H
#define PORT_PACE_REC_H
#include "base.h"
#define PACE_SAMPLES 48u /* vertices a kit hands over per draw for the camera fit */
extern int pace_rec_on;
typedef int (*PaceRead)(u32 addr, void *dst, u32 size); /* the console's guest memory, no side effects; 0 if unmapped */
int pace_rec_option(const char *arg, const char *value); /* 2 if it took the option and its value */
void pace_rec_reader(PaceRead fn);
/* One draw: n object-space positions and the clip positions (x, y, z, w before the divide) the draw made of them. */
/* How well one matrix maps these positions to these clip positions (relative residual; 1 if none does). A kit that
 * does not know which input is the position tries each and hands over the best. */
double pace_rec_residual(const float (*pos)[3], const float (*clip)[4], u32 n);
void pace_rec_draw(const float (*pos)[3], const float (*clip)[4], u32 n);
/* The tick ends: tick number, vertical blank, the machine's clock (ms), and the fixed-function view's forward axis. */
void pace_rec_frame(u32 tick, u32 vblank, double clock_ms, const float view_fwd[3]);
#endif
