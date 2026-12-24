/* audio_ring.c: the last four seconds of sound, for the scene dump (audio/audio.wav): what the player heard before a
 * report, gaps and all. Each output (audio_out.c) has a ring that its device thread writes, at the device's own pace, so a
 * game that stopped for seconds shows as the silence it was. Muted or at volume 0 the game's own samples are kept
 * instead, as it hands them over. A held sound (a menu, a pause, a capture) is not recorded: the play before it stays.
 * Nearest existing: qa_export.c's WAV - a check run's whole sound on a fixed clock, never a live player's. */
#ifndef AUDIO_RING_H
#define AUDIO_RING_H
#include "base.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { AUDIO_RINGS = 8, AUDIO_RING_SECONDS = 4, AUDIO_GAP_LOG = 32 };
void audio_ring_open(int slot, u32 rate); /* the output's device rate; what an earlier output left there stays till then */
/* The device's thread: frames as mixed, times scale (the player's volume taken out). */
void audio_ring_mix(int slot, const float *buf, int frames, int channels, int rate, float scale);
void audio_ring_put(int slot, const void *data, u32 frames, u32 channels, int is_float, u32 rate); /* the game's own */
void audio_ring_gap(int slot, u32 us, int fresh); /* the device ran dry for us more; fresh: a new gap */

typedef struct AudioGap {
    u32 vblank, wall_ms, us;
    int slot;
} AudioGap;
typedef struct AudioShot {
    s16 *pcm;                 /* stereo, malloc'd: audio_shot_free */
    u32 frames, rate, rings;  /* rings: the outputs mixed into it */
    double rms, peak;
    int premix;               /* 1: some of it is the game's own samples, not what the device played */
    AudioGap gaps[AUDIO_GAP_LOG];
    u32 gap_n, gaps_seen;
    int holds, muted, volume; /* when it was taken */
} AudioShot;
int audio_ring_snapshot(AudioShot *s); /* 1: s holds sound; takes no lock the device's thread waits on */
void audio_shot_free(AudioShot *s);
char *audio_shot_wav(const AudioShot *s, size_t *n); /* a WAV file, malloc'd; NULL: no sound */
int audio_shot_take(AudioShot *s); /* audio_diag.c: the snapshot with the volume, mute and holds of now */
struct Json;
void audio_diag_json(struct Json *j, const AudioShot *s); /* audio_diag.c: audio/audio_diag.json */
#ifdef __cplusplus
}
#endif
#endif
