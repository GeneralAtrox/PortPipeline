/* --qa-channel-dump LISTS --qa-channel-dir DIR: on the --qa-pass-dump-frame vblank, each named list (opaque,
 * punch_through, translucent or all) drawn alone on black, as six DIR\pass_<list>_<channel>.png pictures of 640x480. */
#ifndef PVR_CHAN_H
#define PVR_CHAN_H

#include "pvr_int.h"

int pvr_chan_option(const char *arg, const char *value); /* 2 accepted, 0 not ours; a bad value ends the run */
void pvr_chan_force(void); /* pvr_gpu_replay: its one render is the frame, with no --qa-pass-dump-frame */
/* pvr_draw.c, the pipeline bound, before a pass's list is drawn (target: this is the pass dump's frame). Draws the
 * taps over a private copy of the depth buffer and binds the pipeline again; without the option it does nothing. */
void pvr_chan_list(u32 pass, u32 list, int autosort, const PvrScene *s, int target, int gpu_blend);

#endif
