/* The sound output (audio_out.h): SDL3 audio streams on the default device, each scaled by the menu's volume. A WAV dump or a
 * check's answer is the console's own and never scaled. A run with no window (--headless, --no-window: a test) is never
 * heard: its streams play on SDL's dummy device, which takes sound at the real device's pace, so the mix, the peak, the gaps
 * and --audio-dump are as in a play run; whatever --volume or a setting says, nothing reaches the speakers. */
#include <SDL3/SDL.h>
#include "audio_out.h"
#include "netplay.h"
#include "frame_diag.h"
#include "console.h"
#include "host.h"
#include "perf.h"
#include "play_hitch.h"

enum { MAX_OUTS = 8, GAP_MS = 100 };
#define STEER 0.005 /* audio_out_steer plays this much faster or slower for the queue's distance from its margin */
#define TRIM 0.01    /* ordinary clock trim, also the maximum speedup */
#define NET_FLOOR (-0.11) /* 54/60 plus a little headroom to refill */

struct AudioOut {
    SDL_AudioStream *stream;
    u32 rate;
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
    int starving, suppressed;
    float fade; /* device thread only, ramp both edges of pause and fast forward */
    double level;          /* smoothed queue in frames (0: a new sound) */
    double trim;           /* steady correction, kept across sounds only offline */
    u64 steer_ns;
    double net_rate;       /* slew-limited correction during lockstep */
};

static AudioOut g_outs[MAX_OUTS];
static int g_volume = 100, g_muted;
static int g_silent = -1, g_zero; /* host_audio_silent, read once; g_zero: silent on a real driver, every gain 0 */
static SDL_AtomicInt holds;

/* Menus may continue ticking the game on another fiber. Keep draining its
 * streams at device speed, including pull mixers, without changing a kit's
 * own paused/running state, queue target or user volume. */
void audio_hold(int reason, int on)
{
    int old, next;
    do {
        old = SDL_GetAtomicInt(&holds);
        next = on ? old | reason : old & ~reason;
    } while (old != next && !SDL_CompareAndSwapAtomicInt(&holds, old, next));
}

/* A stalled game thread cannot feed SDL, even to fade out. Keep a small
 * silence reserve on the device thread once the ordinary lead is spent.
 * Never run the console mixer or advance a voice from this callback. */
static int bridge_wait(AudioOut *a, u32 pm)
{
    static const u8 silence[4096] = {0};
    int lead = SDL_GetAtomicInt(&a->net_lead);
    if (!lead || !pm || (int)((u32)SDL_GetTicks() - pm) < 30) return 0;
    int bytes = SDL_GetAudioStreamQueued(a->stream);
    if (bytes < 0 || (u32)bytes / a->frame_bytes > (u32)lead / 3u) return SDL_GetAtomicInt(&a->padded) != 0;
    u32 left = (u32)lead - (u32)bytes / a->frame_bytes;
    while (left) {
        u32 n = SDL_min(left, (u32)sizeof silence / a->frame_bytes);
        if (!SDL_PutAudioStreamData(a->stream, silence, (int)(n * a->frame_bytes))) break;
        SDL_AddAtomicInt(&a->put, (int)n);
        SDL_AddAtomicInt(&a->padded, (int)n);
        left -= n;
    }
    return 1;
}

/* Each buffer the output's own logical device mixed, on the device's thread: its frames, through the device's rate and the
 * frequency ratio, are frames taken from the stream. Taking more than was put means the device ran out and played silence
 * (a millisecond or more counts). Resting, the count starts again from what the stream still holds. */
static void SDLCALL on_mix(void *user, const SDL_AudioSpec *spec, float *buf, int bytes)
{
    AudioOut *a = (AudioOut *)user;
    u32 put = (u32)SDL_GetAtomicInt(&a->put), pm = (u32)SDL_GetAtomicInt(&a->put_ms);
    int clipped = 0;
    float peak = 0;
    for (int i = 0; i < bytes / (int)sizeof(float); ++i) {
        float v = SDL_fabsf(buf[i]);
        if (v > peak) peak = v;
        clipped += v > 1.0f;
    }
    int scaled = peak < 2000 ? (int)(peak * 1e6f) : 2000000000;
    if (scaled > SDL_GetAtomicInt(&a->peak)) SDL_SetAtomicInt(&a->peak, scaled);
    if (clipped) SDL_AddAtomicInt(&a->clipped, clipped);
    int waiting = bridge_wait(a, pm);
    if (waiting) put = (u32)SDL_GetAtomicInt(&a->put);
    float target = waiting || SDL_GetAtomicInt(&holds) || port_speed_rate() > 1u ? 0.0f : 1.0f;
    if (SDL_GetAtomicInt(&a->net_lead) && !peak && !a->fade) target = 0;
    if ((target == 0 || a->fade != target) && spec->channels && spec->freq > 0) {
        float step = 500.0f / (float)spec->freq; /* two milliseconds */
        int count = bytes / (int)sizeof(float);
        for (int i = 0; i < count; i += spec->channels) {
            float v = a->fade + (target ? step : -step);
            a->fade = v > 1 ? 1 : v < 0 ? 0 : v;
            for (int c = 0; c < spec->channels; ++c) buf[i + c] *= a->fade;
        }
    }
    if (!pm || (u32)SDL_GetTicks() - pm > GAP_MS || spec->freq <= 0) {
        int q = SDL_GetAudioStreamQueued(a->stream);
        a->took = put - (q > 0 ? (u32)q / a->frame_bytes : 0u), a->acc = 0, a->starving = 0;
        return;
    }
    {
        u64 den = (u64)(u32)spec->freq * 1000000u;
        a->acc += (u64)(u32)(bytes / (int)sizeof(float) / (spec->channels > 0 ? spec->channels : 1)) * a->rate * (u32)SDL_GetAtomicInt(&a->ppm);
        a->took += (u32)(a->acc / den), a->acc %= den;
    }
    {
        int left = (int)(put - a->took);
        SDL_SetAtomicInt(&a->queued_ms, left > 0 ? (int)((u64)left * 1000u / a->rate) : 0);
        if (left >= 0) {
            a->starving = 0;
            return;
        }
        if ((u32)-left >= a->rate / 1000u) {
            if (!a->starving) SDL_AddAtomicInt(&a->gaps, 1);
            a->starving = 1;
            SDL_AddAtomicInt(&a->gap_us, (int)((u64)(u32)-left * 1000000u / a->rate));
        }
        a->took = put; /* the silence took nothing */
    }
}

static void apply_gain(AudioOut *a)
{
    SDL_SetAudioStreamGain(a->stream, g_muted || g_zero ? 0.0f : a->gain * (float)g_volume / 100.0f);
}

/* A silent run (above) asks for the dummy driver before SDL's audio starts, over any SDL_AUDIO_DRIVER; were audio already up
 * on a real driver (nothing in the kit does that), every output stays at 0 gain instead, its peak then 0. */
static void silent_open(int started)
{
    if (g_silent < 0 && (g_silent = host_audio_silent() != 0) != 0 && !SDL_WasInit(SDL_INIT_AUDIO))
        SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
    if (!started || g_silent != 1) return;
    const char *driver = SDL_GetCurrentAudioDriver();
    g_zero = !driver || SDL_strcmp(driver, "dummy") != 0, g_silent = 2; /* 2: checked and logged */
    port_log(g_zero ? "audio: no window, but the %s driver was already up: every output at 0 gain, nothing heard\n"
                    : "audio: no window: the %s driver, nothing heard (the mix, its peak and --audio-dump as in a play run)\n",
             driver ? driver : "no");
}

void audio_set_volume(int percent, int muted)
{
    g_volume = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    g_muted = muted;
    for (int i = 0; i < MAX_OUTS; i++)
        if (g_outs[i].stream) apply_gain(&g_outs[i]);
}

int audio_volume(void) { return g_volume; }

AudioOut *audio_out_open(u32 rate) { return audio_out_open_format(rate, 2, 0); }

AudioOut *audio_out_open_format(u32 rate, u32 channels, int is_float)
{
    SDL_AudioSpec spec;
    AudioOut *a = NULL;
    for (int i = 0; i < MAX_OUTS && !a; i++)
        if (!g_outs[i].stream) a = &g_outs[i];
    if (!a) {
        port_log("audio: more than %d outputs\n", MAX_OUTS);
        return NULL;
    }
    if (channels < 1 || channels > 8) {
        port_log("audio: %u channels: not 1..8\n", channels);
        return NULL;
    }
    spec.format = is_float ? SDL_AUDIO_F32 : SDL_AUDIO_S16;
    spec.channels = (int)channels;
    spec.freq = (int)rate;
    silent_open(0);
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        port_log("audio: no SDL audio (%s)\n", SDL_GetError());
        return NULL;
    }
    silent_open(1);
    a->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (!a->stream) {
        port_log("audio: no output device (%s)\n", SDL_GetError());
        return NULL;
    }
    host_audio_name(port_console.game); /* the volume mixer's name for it (host_app_name.cpp) */
    a->frame_bytes = channels * (is_float ? 4u : 2u), a->gain = 1.0f, a->need = NULL, a->need_user = NULL;
    a->fade = 1, a->suppressed = 0;
    a->steer_ns = 0;
    a->rate = rate, a->ratio = 1.0f, a->level = 0, a->trim = 0, a->took = 0, a->acc = 0, a->starving = 0;
    SDL_SetAtomicInt(&a->put, 0), SDL_SetAtomicInt(&a->put_ms, 0), SDL_SetAtomicInt(&a->ppm, 1000000);
    SDL_SetAtomicInt(&a->net_lead, 0), SDL_SetAtomicInt(&a->padded, 0);
    SDL_SetAtomicInt(&a->gaps, 0), SDL_SetAtomicInt(&a->gap_us, 0);
    SDL_SetAtomicInt(&a->peak, 0), SDL_SetAtomicInt(&a->clipped, 0);
    SDL_SetAtomicInt(&a->queued_ms, 0), SDL_SetAtomicInt(&a->trim_ppm, 0), SDL_SetAtomicInt(&a->active, 1);
    SDL_SetAudioPostmixCallback(SDL_GetAudioStreamDevice(a->stream), on_mix, a);
    apply_gain(a);
    return a;
}

void audio_out_start(AudioOut *a) { SDL_ResumeAudioStreamDevice(a->stream); }

/* Only the producer touches queue state. Clearing here avoids taking any SDL
 * lock from the clock, window or guest scheduler, even during shutdown. */
static int suppress(AudioOut *a)
{
    int fast = port_speed_rate() > 1u;
    if (fast && !a->suppressed) audio_out_clear(a);
    a->suppressed = fast;
    return fast;
}

void audio_out_put(AudioOut *a, const void *frames, u32 bytes)
{
    if (np_silent() || g_audio_preview_mute || suppress(a)) return;
    if (port_game_speed() != 100u) { /* Game speed (speed.c): sound made per tick would come at N % of the rate, a buzz of gaps */
        SDL_SetAtomicInt(&a->put_ms, 0); /* resting: the silence is meant */
        return;
    }
    SDL_AddAtomicInt(&a->put, (int)(bytes / a->frame_bytes)); /* counted first: a count ahead of the stream can only miss a gap */
    u64 began = perf_timer_begin(), start = hitch_begin();
    SDL_PutAudioStreamData(a->stream, frames, (int)bytes);
    hitch_end(HT_AUDIO, start);
    perf_timer_end(PERF_T_AUDIO, began);
    SDL_SetAtomicInt(&a->put_ms, (int)((Uint32)SDL_GetTicks() | 1u));
}

u32 audio_out_gaps(AudioOut *a, u32 *missing_us)
{
    if (missing_us) *missing_us = (u32)SDL_GetAtomicInt(&a->gap_us);
    return (u32)SDL_GetAtomicInt(&a->gaps);
}

u32 audio_out_queued(AudioOut *a)
{
    if (suppress(a)) return 0;
    int n = SDL_GetAudioStreamQueued(a->stream);
    return n < 0 ? 0u : (u32)n;
}

void audio_out_clear(AudioOut *a)
{
    SDL_ClearAudioStream(a->stream);
    audio_out_rest(a);
}

static void set_ratio(AudioOut *a, float r)
{
    SDL_SetAtomicInt(&a->ppm, (int)(r * 1e6f + 0.5f));
    SDL_SetAudioStreamFrequencyRatio(a->stream, r);
}

void audio_out_rest(AudioOut *a) /* what follows is a new sound: at the plain speed */
{
    SDL_SetAtomicInt(&a->put_ms, 0);
    SDL_SetAtomicInt(&a->net_lead, 0);
    SDL_SetAtomicInt(&a->padded, 0);
    if (a->level > 0) set_ratio(a, a->ratio);
    if (a->steer_ns) {
        a->steer_ns = 0, a->trim = 0;
        SDL_SetAtomicInt(&a->trim_ppm, 0);
    }
    a->level = 0;
}

void audio_out_ratio(AudioOut *a, float ratio) { a->ratio = ratio, set_ratio(a, ratio); }

/* Network ticks can produce less PCM per second than the device consumes.
 * Filter callback-sized ripples, learn sustained queue error and limit the
 * rate change by elapsed time, independent of how many puts a tick makes. */
static double net_steer(AudioOut *a, u32 queued, u32 target)
{
    u64 now = SDL_GetTicksNS();
    if (!a->steer_ns) {
        a->level = target;
        a->net_rate = a->trim;
        a->steer_ns = now;
    }
    double dt = SDL_min((double)(now - a->steer_ns) * 1e-9, 0.05);
    a->steer_ns = now;
    a->level += (queued - a->level) * dt / (0.07 + dt);
    double error = SDL_clamp((a->level - target) / target, -1.0, 1.0);
    error -= SDL_clamp(error, -0.035, 0.035); /* ignore small changes in callback phase */
    a->trim = SDL_clamp(a->trim + error * dt * 0.5, NET_FLOOR, TRIM);
    double want = SDL_clamp(a->trim + error * 0.45, NET_FLOOR, TRIM);
    /* Short queues have less time to absorb a sustained deficit. */
    double limit = dt * SDL_clamp(0.014 * a->rate / target, 0.12, 0.20);
    a->net_rate += SDL_clamp((want - a->net_rate) * dt / (0.05 + dt), -limit, limit);
    return 1.0 + a->net_rate;
}

float audio_out_steer(AudioOut *a, u32 queued, u32 target)
{
    double e, r;
    if (suppress(a)) return a->ratio;
    int online = target && np_current();
    SDL_SetAtomicInt(&a->net_lead, !a->need && online ? (int)SDL_min(target, a->rate / 10u) : 0);
    int padded = SDL_SetAtomicInt(&a->padded, 0);
    if (padded) {
        a->level = target;
        port_log("audio: network wait padded %d frames, queued %u\n", padded, queued);
    }
    if (online) r = net_steer(a, queued, target);
    else {
        if (a->steer_ns) a->steer_ns = 0, a->level = a->trim = 0;
        a->level = a->level > 0 ? a->level + ((double)queued - a->level) / 50.0 : (double)queued + 0.5;
        e = target ? (a->level - target) / (double)target : 0;
        e = SDL_clamp(e, -1.0, 1.0);
        a->trim = SDL_clamp(a->trim + e * 2e-5, -TRIM, TRIM);
        r = SDL_clamp(1.0 + a->trim + e * STEER, 1 - TRIM, 1 + TRIM);
    }
    SDL_SetAtomicInt(&a->trim_ppm, (int)(a->trim * 1e6));
    r = SDL_floor(r * 10000.0 + 0.5) / 10000.0; /* steps of 0.01 %: no call for a change too small to hear */
    if ((int)(r * a->ratio * 1e6 + 0.5) != SDL_GetAtomicInt(&a->ppm)) set_ratio(a, (float)(r * a->ratio));
    return (float)r;
}

float audio_out_trim(AudioOut *a) { return (float)a->trim; }
u64 audio_out_now_ns(void) { return SDL_GetTicksNS(); }

static void SDLCALL on_need(void *user, SDL_AudioStream *stream, int additional, int total)
{
    AudioOut *a = (AudioOut *)user;
    (void)stream;
    (void)total;
    if (a->need && additional > 0) a->need(a->need_user, a, (u32)additional);
}

void audio_out_pull(AudioOut *a, void (*need)(void *user, AudioOut *a, u32 bytes), void *user)
{
    SDL_LockAudioStream(a->stream);
    a->need = need, a->need_user = user;
    SDL_UnlockAudioStream(a->stream);
    SDL_SetAudioStreamGetCallback(a->stream, need ? on_need : NULL, need ? a : NULL);
}

void audio_out_gain(AudioOut *a, float gain)
{
    a->gain = gain < 0 ? 0.0f : gain > 1 ? 1.0f : gain;
    apply_gain(a);
}

void audio_out_pause(AudioOut *a) { SDL_PauseAudioStreamDevice(a->stream); }

void audio_out_lock(AudioOut *a, int on)
{
    if (!a || !a->stream) return;
    if (on) SDL_LockAudioStream(a->stream);
    else SDL_UnlockAudioStream(a->stream);
}

void audio_out_flush(AudioOut *a) { SDL_FlushAudioStream(a->stream); }

void audio_out_close(AudioOut *a)
{
    if (!a || !a->stream) return;
    SDL_SetAudioStreamGetCallback(a->stream, NULL, NULL);
    SDL_SetAudioPostmixCallback(SDL_GetAudioStreamDevice(a->stream), NULL, NULL);
    SDL_SetAtomicInt(&a->active, 0);
    SDL_DestroyAudioStream(a->stream);
    a->stream = NULL;
}
u32 audio_out_device_us(AudioOut *a)
{
    SDL_AudioSpec spec;
    int frames = 0;
    if (!SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(a->stream), &spec, &frames) || frames <= 0 || spec.freq <= 0) return 0;
    return (u32)((u64)frames * 1000000u / (u32)spec.freq);
}

void audio_out_snapshot(SoundSnapshot *p)
{
    *p = (SoundSnapshot){0};
    for (int i = 0; i < MAX_OUTS; i++) {
        AudioOut *a = &g_outs[i];
        if (!SDL_GetAtomicInt(&a->active)) continue;
        double peak = SDL_GetAtomicInt(&a->peak) * 1e-6;
        if (peak > p->peak) p->peak = peak;
        p->clipped += (u32)SDL_GetAtomicInt(&a->clipped);
        p->gaps += (u32)SDL_GetAtomicInt(&a->gaps);
        p->gap_us += (u32)SDL_GetAtomicInt(&a->gap_us);
        int ms = SDL_GetAtomicInt(&a->queued_ms);
        if (ms >= p->queued_ms) {
            p->queued_ms = ms;
            p->trim_pct = SDL_GetAtomicInt(&a->trim_ppm) * 0.0001;
            p->ppm = SDL_GetAtomicInt(&a->ppm);
        }
    }
}
