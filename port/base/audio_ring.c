/* The last seconds of sound (audio_ring.h). */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "audio_ring.h"
#include "console.h"

enum { MARGIN = 4096 }; /* frames a writer may overwrite while they are copied */

typedef struct Ring {
    s16 *pcm;
    u32 cap;                 /* frames */
    volatile LONG rate;      /* frames a second; what was written at another rate is forgotten */
    volatile LONG64 written; /* frames in all */
    volatile LONG64 last_ms; /* GetTickCount64 at the last write */
    volatile LONG premix;
    u32 step;                /* audio_ring_put's place between two of its samples, 16.16 */
} Ring;

static Ring g_ring[AUDIO_RINGS];
static AudioGap g_gap[AUDIO_GAP_LOG];
static volatile LONG g_gaps;                   /* gaps logged in all */
static volatile LONG g_open[AUDIO_RINGS];      /* the slot's last gap + 1, while it may go on */
static SRWLOCK g_lock = SRWLOCK_INIT;          /* a ring made anew against a snapshot; no writer takes it */
static ULONGLONG g_t0;

void audio_ring_open(int slot, u32 rate)
{
    Ring *r = &g_ring[slot];
    u32 cap = (rate < 8000u ? 8000u : rate > 192000u ? 192000u : rate) * AUDIO_RING_SECONDS + MARGIN;
    AcquireSRWLockExclusive(&g_lock); /* the slot's output is not playing yet: its device thread writes nothing */
    if (!g_t0) g_t0 = GetTickCount64();
    if (r->cap < cap) {
        s16 *pcm = (s16 *)malloc((size_t)cap * 4u);
        if (pcm) {
            free(r->pcm);
            r->pcm = pcm, r->cap = cap;
        }
        r->written = 0;
    }
    if ((u32)r->rate != rate) r->rate = (LONG)rate, r->written = 0;
    r->premix = 0, r->step = 0;
    g_open[slot] = 0;
    ReleaseSRWLockExclusive(&g_lock);
}

static s16 to_s16(float v) { return (s16)(v >= 1.0f ? 32767 : v <= -1.0f ? -32767 : (int)(v * 32767.0f)); }

/* n more frames' place; two writers (the volume just muted) get places apart. */
static u64 reserve(Ring *r, u32 n) { return (u64)InterlockedExchangeAdd64(&r->written, n); }

static void fold(const float *in, u32 channels, float *l, float *rt)
{
    *l = in[0], *rt = channels > 1 ? in[1] : in[0];
    if (channels == 4) *l += 0.707f * in[2], *rt += 0.707f * in[3];
    if (channels >= 6) { /* front left, right, centre, low, back left, right (and the sides) */
        *l += 0.707f * (in[2] + in[4] + (channels == 8 ? in[6] : 0));
        *rt += 0.707f * (in[2] + in[5] + (channels == 8 ? in[7] : 0));
    }
}

void audio_ring_mix(int slot, const float *buf, int frames, int channels, int rate, float scale)
{
    Ring *r = &g_ring[slot];
    if (!r->pcm || frames <= 0 || (u32)frames > r->cap || rate <= 0) return;
    if (r->rate != rate) { /* the default device changed to one at another rate */
        if ((u32)rate * AUDIO_RING_SECONDS + MARGIN > r->cap && rate > 192000) return;
        r->rate = rate;
        InterlockedExchange64(&r->written, 0);
    }
    u64 at = reserve(r, (u32)frames);
    for (int i = 0; i < frames; i++, buf += channels) {
        float l, rt;
        s16 *to = r->pcm + (size_t)((at + (u32)i) % r->cap) * 2u;
        fold(buf, (u32)channels, &l, &rt);
        to[0] = to_s16(l * scale), to[1] = to_s16(rt * scale);
    }
    r->premix = 0;
    InterlockedExchange64(&r->last_ms, (LONG64)GetTickCount64());
}

void audio_ring_put(int slot, const void *data, u32 frames, u32 channels, int is_float, u32 rate)
{
    Ring *r = &g_ring[slot];
    if (!r->pcm || !frames || !rate || !r->rate || channels > 8) return;
    u32 step = (u32)(((u64)rate << 16) / (u32)r->rate), n = 0;
    if (!step) return;
    for (u64 p = r->step; p >> 16 < frames; p += step) n++;
    if (!n || n > r->cap) return;
    u64 at = reserve(r, n), p = r->step;
    for (u32 i = 0; i < n; i++, p += step) { /* the nearest earlier sample: this is evidence, not playback */
        float in[8], l, rt;
        size_t from = (size_t)(p >> 16) * channels;
        for (u32 c = 0; c < channels; c++)
            in[c] = is_float ? ((const float *)data)[from + c] : (float)((const s16 *)data)[from + c] / 32768.0f;
        fold(in, channels, &l, &rt);
        s16 *to = r->pcm + (size_t)((at + i) % r->cap) * 2u;
        to[0] = to_s16(l), to[1] = to_s16(rt);
    }
    r->step = (u32)(p - ((u64)frames << 16));
    r->premix = 1;
    InterlockedExchange64(&r->last_ms, (LONG64)GetTickCount64());
}

void audio_ring_gap(int slot, u32 us, int fresh)
{
    if (fresh) {
        LONG n = InterlockedIncrement(&g_gaps) - 1;
        AudioGap *g = &g_gap[(u32)n % AUDIO_GAP_LOG];
        g->us = us, g->slot = slot, g->vblank = port_vblank_count();
        g->wall_ms = (u32)(GetTickCount64() - g_t0);
        g_open[slot] = n + 1;
    } else if (g_open[slot] && (u32)(g_gaps - g_open[slot]) < AUDIO_GAP_LOG) {
        AudioGap *g = &g_gap[(u32)(g_open[slot] - 1) % AUDIO_GAP_LOG];
        if (g->us < 0x7fffffffu - us) g->us += us;
    }
}

/* The ring's last frames in order, malloc'd; copied again if the writer came round meanwhile. */
static s16 *copy_ring(Ring *r, u32 *n)
{
    s16 *out = (s16 *)malloc((size_t)r->cap * 4u);
    for (int tries = 0; out && tries < 3; tries++) {
        u64 w = (u64)InterlockedCompareExchange64(&r->written, 0, 0);
        u32 most = r->cap - MARGIN, want = (u32)r->rate * AUDIO_RING_SECONDS;
        if (want < most) most = want;
        *n = w < most ? (u32)w : most;
        u32 from = (u32)((w - *n) % r->cap), first = r->cap - from < *n ? r->cap - from : *n;
        memcpy(out, r->pcm + (size_t)from * 2u, (size_t)first * 4u);
        memcpy(out + (size_t)first * 2u, r->pcm, (size_t)(*n - first) * 4u);
        if ((u64)InterlockedCompareExchange64(&r->written, 0, 0) - w <= MARGIN) return out;
    }
    free(out);
    return NULL;
}

int audio_ring_snapshot(AudioShot *s)
{
    s16 *part[AUDIO_RINGS] = {0};
    u32 n[AUDIO_RINGS] = {0}, rate[AUDIO_RINGS] = {0};
    LONG64 last[AUDIO_RINGS] = {0}, newest = 0;
    float *mix;
    memset(s, 0, sizeof *s);
    AcquireSRWLockShared(&g_lock);
    for (int i = 0; i < AUDIO_RINGS; i++) {
        Ring *r = &g_ring[i];
        if (!r->pcm || !r->written || !r->rate) continue;
        last[i] = InterlockedCompareExchange64(&r->last_ms, 0, 0);
        rate[i] = (u32)r->rate;
        part[i] = copy_ring(r, &n[i]);
        if (!part[i]) continue;
        s->premix |= r->premix != 0;
        if (last[i] > newest) newest = last[i];
        if (rate[i] > s->rate) s->rate = rate[i];
    }
    ReleaseSRWLockShared(&g_lock);
    s->gaps_seen = (u32)g_gaps;
    s->gap_n = s->gaps_seen < AUDIO_GAP_LOG ? s->gaps_seen : AUDIO_GAP_LOG;
    for (u32 i = 0; i < s->gap_n; i++) s->gaps[i] = g_gap[(s->gaps_seen - s->gap_n + i) % AUDIO_GAP_LOG];
    u32 span = s->rate * AUDIO_RING_SECONDS, longest = 0;
    mix = span ? (float *)calloc((size_t)span * 2u, sizeof *mix) : NULL;
    for (int i = 0; i < AUDIO_RINGS; i++) {
        u64 late = part[i] ? (u64)(newest - last[i]) * s->rate / 1000u : 0; /* it stopped this long before the others */
        if (late * 1000u < 50u * (u64)s->rate) late = 0;                     /* a device buffer apart: together */
        if (part[i] && mix && late < span) {
            u32 end = span - (u32)late, k = 0;
            for (; k < end; k++) { /* from the last frame back, at the shared rate */
                u64 back = (u64)k * rate[i] / s->rate;
                if (back >= n[i]) break;
                const s16 *from = part[i] + (size_t)(n[i] - 1u - (u32)back) * 2u;
                float *to = mix + (size_t)(end - 1u - k) * 2u;
                to[0] += from[0], to[1] += from[1];
            }
            if (k && k + (u32)late > longest) longest = k + (u32)late;
            s->rings += k != 0;
        }
        free(part[i]);
    }
    if (mix && longest && (s->pcm = (s16 *)malloc((size_t)longest * 4u)) != NULL) {
        const float *from = mix + (size_t)(span - longest) * 2u;
        double sum = 0;
        s->frames = longest;
        for (size_t i = 0; i < (size_t)longest * 2u; i++) {
            float v = from[i] > 32767.0f ? 32767.0f : from[i] < -32768.0f ? -32768.0f : from[i];
            double a = fabs((double)v) / 32768.0;
            s->pcm[i] = (s16)v;
            sum += a * a;
            if (a > s->peak) s->peak = a;
        }
        s->rms = sqrt(sum / ((double)longest * 2.0));
    }
    free(mix);
    return s->pcm != NULL;
}

void audio_shot_free(AudioShot *s)
{
    free(s->pcm);
    s->pcm = NULL, s->frames = 0;
}

char *audio_shot_wav(const AudioShot *s, size_t *n)
{
    u32 bytes = s->frames * 4u;
    char *p = s->pcm && s->frames ? (char *)malloc(44u + bytes) : NULL;
    const u32 rate = s->rate, words[11] = {0x46464952u, 36u + bytes, 0x45564157u, 0x20746d66u, 16u, 1u | 2u << 16,
                                           rate, rate * 4u, 4u | 16u << 16, 0x61746164u, bytes}; /* RIFF WAVE, 16-bit stereo */
    if (!p) return NULL;
    memcpy(p, words, 44);
    memcpy(p + 44, s->pcm, bytes);
    *n = 44u + (size_t)bytes;
    return p;
}
