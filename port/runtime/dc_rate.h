/* The game's tick rate, for every port with compiled native functions: the game's own (native_c/manifest.json
 * "tick_rate"), or the choice of it that --sim-hz or --tick-hz names.
 *
 * The game says how many vertical blanks a frame stays (kmSetWaitVsyncCount): 2 is 30 ticks a second. Kamui's flip asks
 * here how many this one waits, so a faster rate needs no hook and no change to the game's main loop. The vertical
 * blank stays at 60 a second, with the sound, timers and pads it drives.
 *
 * Only the pace is the kit's. At 60 the game's loop runs two passes in the time of one, so what a pass moves must be
 * scaled by the native functions that move it: dc_rate_steps and dc_rate_between are for them. At the game's own rate
 * steps is 1, between is 0 and every wait is the original's, whatever number of blanks the game asks for. */
#ifndef DC_RATE_H
#define DC_RATE_H

#include "dc_native_c.h"
#include <stdint.h>

unsigned dc_rate_own_hz(void);
float dc_rate_scale(void);
unsigned dc_rate_subtick(void);
int32_t dc_rate_q16_step(int32_t vel_q16, int32_t *carry_q16);

unsigned dc_rate_hz(void);      /* the target, 0: the game's own rate */
unsigned dc_rate_steps(void);   /* passes of the loop in one original tick: 1, 2 at 60 for a 30 Hz game, 4 at 120 */
int dc_rate_between(void);      /* this pass lies between two original ticks (never when steps is 1) */
unsigned dc_rate_blanks(unsigned count); /* whole vertical blanks a frame of count stays at the target, at least 1 */

/* The kit's side. */
int dc_rate_start(const DcNativeC *n);
void dc_rate_count(unsigned count);    /* the game set its vertical blanks a frame */
unsigned dc_rate_flip(unsigned count); /* the blanks this flip waits; the pass ends. 0: a second flip in the same blank */
void dc_rate_space(void);              /* after the blank wait, pace the completed pass */

#endif
