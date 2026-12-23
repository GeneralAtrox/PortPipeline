/* play_window.c: the last few seconds of shown frames' make times, and the stretch since the last mark, from play_stats.c's
 * own make time (no measurement of its own). For a live readout and a per-mode line in the game log. */
#ifndef PORT_PLAY_WINDOW_H
#define PORT_PLAY_WINDOW_H
#include "base.h"
void play_window_add(u64 make_us); /* play_stats.c: each shown frame's make time, loading screens left out */
/* While fast forward is held (the kit says so each tick) frames are left out of both: they are not play. */
void play_window_fast(int on);
int play_window_fast_frames(void); /* frames left out so far */
/* The frames shown in the last `secs` seconds: their count a second and make time p50/p99 in ms; 0 if none. */
int play_window_recent(double secs, double *fps, double *p50, double *p99);
/* Logs (game log) the make times since the last call: "frame times <label>: N frames, p50 .. p99 .. ms (bar ..)", then
 * starts a new stretch. */
void play_window_stretch(const char *label, double bar_ms);
#endif
