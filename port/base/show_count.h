/* The counts taken from the swap chain's frame-latency object (show_count.c). */
#ifndef SHOW_COUNT_H
#define SHOW_COUNT_H

int show_count_take(void *latency, unsigned wait_ms); /* 1 if a count is held: a Present now would not block */
void show_count_used(void *latency);                  /* a frame was presented with one of them */
long show_count_held(void);                           /* how many are held */

/* Called under the device lock. Keep simulation and scrubber capture independent
 * of a slower window. The threaded CPU presenter schedules its own slots. */
static inline int show_count_skip(unsigned fps, unsigned hz, long long now, long long freq)
{
    static long long due;
    static unsigned last;
    if (fps != last || !fps || fps >= hz) due = 0;
    last = fps;
    if (!fps || fps >= hz) return 0;
    if (now < due) return 1;
    long long step = freq / fps;
    if (now - due >= step) due = now;
    due += step;
    return 0;
}
#endif
