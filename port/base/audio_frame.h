/* Crystal-paced consoles submit one interleaved stereo buffer per guest tick. */
#pragma once
#include "audio_out.h"

#ifdef __cplusplus
extern "C" {
#endif
typedef struct AudioFrame {
    AudioOut *out;
    FILE *wav;
    u32 rate, target, low, high, observations, late;
    u64 ticks, submitted, expected, total, bytes, last;
    double tick_us, pairs_per_tick;
    float steer;
    int running, failed;
    s16 tail[2];
} AudioFrame;

int audio_frame_open(AudioFrame *a, u32 rate, double hz, int live, const char *wav);
void audio_frame_push(AudioFrame *a, const s16 (*pcm)[2], u32 pairs, unsigned speed, int silent);
int audio_frame_close(AudioFrame *a);
#ifdef __cplusplus
}
#endif
