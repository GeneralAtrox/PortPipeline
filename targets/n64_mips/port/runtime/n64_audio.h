#pragma once
#include "n64.h"
extern int nead;
void stems_init(void);
float voice_gain(u32 state);
float reverb_gain(void);
void audio_open(const char *path,int silent,u32 buffer_ms);
extern u32 audio_wav_from; /* --wav-from: the first VI the WAV keeps, to pair a window with a reference */
void audio_clear(void);
void audio_close(void);
u32 audio_gaps(void); /* times the device ran dry */
static inline s16 clamp16(s64 v) { return (s16)(v<-32768?-32768:v>32767?32767:v); }
