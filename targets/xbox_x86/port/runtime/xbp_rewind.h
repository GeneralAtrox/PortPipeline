/* Same-process only. Init after memory setup, tick on the guest at the end
 * of Swap. A request is consumed at the next tick on the emulation thread. */
#ifndef XBP_REWIND_H
#define XBP_REWIND_H
#ifdef __cplusplus
extern "C" {
#endif
int xbp_rewind_init(void);
void xbp_rewind_tick(void);
int xbp_rewind_step_back(int seconds); /* 1..60, returns 1 if queued */
void xbp_rewind_shutdown(void);
#ifdef __cplusplus
}
#endif
#endif
