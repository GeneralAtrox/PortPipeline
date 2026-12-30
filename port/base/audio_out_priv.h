/* Private to audio_out.c and audio_diag.c: an output's state. */
#ifndef AUDIO_OUT_PRIV_H
#define AUDIO_OUT_PRIV_H
#include <SDL3/SDL.h>
#include "audio_out.h"

enum { MAX_OUTS = 8 };

struct AudioOut {
    SDL_AudioStream *stream;
    u32 rate;
    u32 channels, is_float;
    u32 frame_bytes;       /* one sample frame: 4 for 16-bit stereo */
    float gain;            /* audio_out_gain's (1 unless the game sets one) */
    void (*need)(void *user, AudioOut *a, u32 bytes);
    void *need_user;
    float ratio;           /* audio_out_ratio's */
    SDL_AtomicInt put;     /* sample frames put (wrapping) */
    SDL_AtomicInt put_ms;  /* SDL_GetTicks() of the last put (0: resting, the silence after it is meant) */
    SDL_AtomicInt ppm;     /* the stream's frequency ratio in millionths, as the device thread reads it */
    SDL_AtomicInt peak, clipped, queued_ms, trim_ppm, active;
    SDL_AtomicInt net_lead, padded; /* pushed network audio only, in input frames */
    SDL_AtomicInt gaps;    /* times the device took more than was put, mid-sound: it played silence */
    SDL_AtomicInt gap_us;  /* the silence */
    u32 took;              /* the device thread's own: frames taken by its count, the remainder, and a gap counting once */
    u64 acc;
    int starving, suppressed, dummy;
    float fade; /* device thread only, ramp both edges of pause and fast forward */
    double level;          /* smoothed queue in frames (0: a new sound) */
    double trim;           /* steady correction, kept across sounds only offline */
    u64 steer_ns;
    double net_rate;       /* slew-limited correction during lockstep */
};

extern AudioOut g_outs[MAX_OUTS];
int audio_out_muted(void); /* nothing reaches the device: muted, at volume 0 or a silent run on a real driver */
int audio_out_holds(void); /* audio_hold's reasons now */

#endif
