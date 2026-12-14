#ifndef SAT_STEMS_H
#define SAT_STEMS_H
#include "sat.h"

int sat_stems_begin(void);
int sat_stems_option(const char *arg, const char *value);
int sat_stems_finish(void);
void sat_stems_movie(s16 *samples, u32 frames);
const u8 *sat_stems_cd(const u8 *raw);
void sat_stems_flush(void);
void sat_stems_output(int live);
void sat_stems_headroom(void);
const s16 *sat_stems_scsp(const s16 *dry, u32 frames, int capture);

/* The sound worker builds one frame of effect returns alongside the unmodified PCM.
 * Only the game thread (after the join) reads it and resets the write cursor. */
enum { SAT_AUDIO_FRAMES = 2048 };
extern int sat_effects_on;
extern float sat_effects_return[SAT_AUDIO_FRAMES * 2];
void sat_effects_reset(void);
void sat_effects_frame(void);
int sat_effects_begin(u32 n);
void sat_effects_send(u32 channel, u32 i, float sample);
void sat_effects_mix(u32 n, float volume);
#endif
