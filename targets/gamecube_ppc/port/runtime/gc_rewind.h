/* Same-process only. Run init before the first guest call, tick once at the
 * end of gc_tick_end, and shutdown on the emulation thread. A step queues
 * a request for the next tick. Returning from a successful restore resumes
 * the saved tick's continuation, possibly on another guest fiber. */
#ifndef GC_REWIND_H
#define GC_REWIND_H

#ifdef __cplusplus
extern "C" {
#endif
int gc_rewind_init(void);
void gc_rewind_tick(void);
int gc_rewind_step_back(int seconds);
void gc_rewind_shutdown(void);
#ifdef __cplusplus
}
#endif
#endif
