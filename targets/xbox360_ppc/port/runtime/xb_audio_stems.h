/* The guest mixer owns its sends and DSP. The kit has access to decoded
 * sources before that mix, and to the speaker feeds after it. */
#ifndef XB_AUDIO_STEMS_H
#define XB_AUDIO_STEMS_H
#include "audio_stems.h"

typedef struct {
    float master, xma, pcm, front, centre, surround;
    float music, effects, voices;
} XbAudioGains;

extern XbAudioGains xb_audio;
void xb_audio_begin(void);
int xb_audio_finish(void);

#endif
