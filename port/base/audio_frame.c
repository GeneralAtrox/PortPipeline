/* Nearest existing: audio_out.c owns the device. This layer owns frame
   buffering, speed changes and an optional capture of the unmodified mix. */
#include "audio_frame.h"
#include <string.h>

static int header(AudioFrame *a)
{
    u32 bytes = (u32)a->bytes;
    u32 h[] = {0x46464952, 36 + bytes, 0x45564157, 0x20746d66, 16,
               0x00020001, a->rate, a->rate * 4, 0x00100004, 0x61746164, bytes};
    return !fseek(a->wav, 0, SEEK_SET) && fwrite(h, sizeof h, 1, a->wav) == 1;
}

int audio_frame_open(AudioFrame *a, u32 rate, double hz, int live, const char *wav)
{
    memset(a, 0, sizeof *a);
    if (!rate || hz <= 0) return 0;
    a->rate = rate;
    a->tick_us = 1000000.0 / hz;
    a->pairs_per_tick = rate / hz;
    a->steer = 1;
    if (wav) {
        a->wav = port_fopen(wav, "wb");
        if (!a->wav || !header(a)) return 0;
    }
    if (live && (a->out = audio_out_open(rate))) {
        u32 period = audio_out_device_us(a->out);
        u32 lead = period + 15000;
        if (lead < 2 * a->tick_us) lead = (u32)(2 * a->tick_us + 0.999);
        a->target = (u32)(((u64)rate * lead + 999999) / 1000000);
        port_log("audio frame: %u Hz, device %u us, target %u pairs, %.6f Hz crystal\n",
                 rate, period, a->target, hz);
    }
    return 1;
}

/* Fade from silence into a new stream, or from the last pair to silence.
   Leaving the queued tail in place avoids a hard cut on a speed change. */
static void fade(AudioFrame *a, const s16 (*pcm)[2], u32 n)
{
    s16 buf[240][2];
    for (u32 i = 0; i < n; ++i)
        for (u32 j = 0; j < 2; ++j)
            buf[i][j] = (s16)(pcm ? pcm[i][j] * (int)(i+1) / (int)n
                                  : a->tail[j] * (int)(n-1-i) / (int)n);
    audio_out_put(a->out, buf, n * 4);
}

void audio_frame_push(AudioFrame *a, const s16 (*pcm)[2], u32 pairs, unsigned speed, int silent)
{
    if (a->wav && !a->failed) {
        if (a->bytes + 4ull*pairs > UINT32_MAX - 36 || fwrite(pcm, 4, pairs, a->wav) != pairs)
            a->failed = 1;
        else a->bytes += 4ull*pairs;
    }
    AudioOut *out = a->out;
    if (!out) return;
    ++a->ticks;
    if (silent || speed != 1) {
        if (a->running) {
            fade(a, NULL, 240);
            audio_out_rest(out);
            a->running = 0;
        }
        a->last = 0;
        return;
    }
    a->expected += (u64)((double)a->ticks * a->pairs_per_tick) -
                   (u64)((double)(a->ticks-1) * a->pairs_per_tick);
    if (!pairs) return;
    u64 now = audio_out_now_ns();
    u32 q = audio_out_queued(out) / 4;
    if (!a->last) {
        audio_out_pause(out);
        audio_out_clear(out);
        q = 0;
        a->late = 0;
    } else if (a->running) {
        double late = (double)(now - a->last) / 1000 - a->tick_us;
        a->late = a->late * 49 / 50;
        if (late > a->late) a->late = late > 40000 ? 40000 : (u32)late;
        if (!a->observations || q < a->low) a->low = q;
        if (q > a->high) a->high = q;
        ++a->observations;
        a->total += q;
        a->steer = audio_out_steer(out, q, a->target + (u32)((u64)a->rate * a->late / 1000000));
    }
    u32 start = a->last ? 0 : pairs < 240 ? pairs : 240;
    if (start) fade(a, pcm, start);
    if (pairs > start) audio_out_put(out, pcm + start, (pairs - start) * 4);
    memcpy(a->tail, pcm[pairs - 1], sizeof a->tail);
    a->submitted += pairs;
    a->last = now;
    /* Hold whole guest frames while paused. Start with the margin plus
       one tick to consume before the next submission. */
    if (!a->running && q + 2 >= a->target) {
        audio_out_start(out);
        a->running = 1;
    }
}

int audio_frame_close(AudioFrame *a)
{
    if (a->wav) {
        if (!header(a)) a->failed = 1;
        if (fclose(a->wav)) a->failed = 1;
        a->wav = NULL;
    }
    if (a->out) {
        u32 us;
        audio_out_pause(a->out);
        u32 gaps = audio_out_gaps(a->out, &us);
        double ms = 1000.0 / a->rate;
        port_log("audio verdict: %s rate=%u submitted=%llu expected=%llu gaps=%u gap_ms=%.3f "
                 "queue_ms_min=%.3f/avg=%.3f/max=%.3f steer_pct=%.4f/trim_pct=%.4f\n",
                 !a->failed && !gaps && a->observations && a->expected == a->submitted ? "pass" : "fail",
                 a->rate, a->submitted, a->expected, gaps, us / 1000.0, a->low * ms,
                 a->observations ? (double)a->total * ms / a->observations : 0, a->high * ms,
                 (a->steer - 1.0) * 100, audio_out_trim(a->out) * 100.0);
        audio_out_close(a->out);
        a->out = NULL;
    }
    return !a->failed;
}
