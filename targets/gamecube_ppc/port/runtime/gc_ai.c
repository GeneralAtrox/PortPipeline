/* The audio DMA (0xcc005030..0x503a, started by 0x5036's bit 15) played on the time base: at each block group's start
 * the registers are latched, its samples (big-endian 16-bit stereo, right first) go to the base's sound output and the
 * AID interrupt tells the game it may set the next buffer (MusyX's salCallback does, and runs its synth tick there).
 * The rate is AICR's (0xcc006c00 bit 6: 32 kHz, else 48 kHz). A headless run opens no device; GC_WAV=PATH writes what
 * was played as a WAV file, and the report gives the level (frames not silent, peak, RMS) either way.
 *
 * Nearest existing: targets/xbox360_ppc/port/runtime/xb_sound_out.c (the Xbox 360's mixed sound into the same output,
 * XB_WAV); here the console's own DMA is the clock. */
#include "gc_rewind_internal.h"
#include "audio_rate.h"
#include "qa_export.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "gc.h"
#include "base.h"
#include "present.h"
#include "audio_out.h"
#include "audio_stems.h"

u64 gc_ai_proof_hash;
static int s_on, s_reloaded;
static u64 s_due, s_len_tb;
static u32 s_rate, s_starts, s_groups, s_skips, s_peak, s_first_frame, s_need, s_blocks;
static u64 s_frames, s_loud;
static double s_sum2;
static AudioOut *s_out;
static FILE *s_wav;
static const char *s_wav_path;

void gc_ai_wav_option(const char *path) { s_wav_path = path; }

static void wav_header(u32 frames)
{
    u32 v[11] = {0x46464952u, 36u + frames * 4u, 0x45564157u, 0x20746D66u, 16u, 0x00020001u, s_rate, s_rate * 4u, 0x00100004u,
                 0x61746164u, frames * 4u};
    fseek(s_wav, 0, SEEK_SET);
    fwrite(v, 4, 11, s_wav);
    fseek(s_wav, 0, SEEK_END);
}

static void open_outputs(void)
{
    const char *wav = s_wav_path ? s_wav_path : getenv("GC_WAV");
    s_rate = gc_reg(0x6C00u, 4) >> 6 & 1u ? 32000u : 48000u;
    if (wav && !s_wav && !fopen_s(&s_wav, wav, "wb")) wav_header(0);
    const char *driver = getenv("SDL_AUDIO_DRIVER");
    int test_output = driver && !strcmp(driver, "dummy"); /* a headless run asks for a silent device, so a scene bundle has its sound */
    if ((!g_gfx.headless || test_output) && !s_out && (s_out = audio_out_open(s_rate)) != NULL) audio_out_start(s_out);
}

/* A block group to the device. The AI's clock is the time base, the device's its own: the queue is held at LEAD_MS by
 * playing up to 1 % faster or slower (audio_out_steer), so it neither runs dry (the device plays silence between blocks, a
 * crackle) nor fills until blocks are dropped (each a step in the wave, a click). A queue found empty (the start, or after
 * the game stopped for a while) is given the margin as silence first, one gap instead of a gap at every block. */
#define LEAD_MS 60u
static u32 s_leads, s_dropped, s_seen_gaps;
static void to_device(const s16 *buf, u32 n)
{
    static const s16 zero[2u * 32000u * LEAD_MS / 1000u] = {0};
    u32 q = audio_out_queued(s_out) / 4u, lead = s_rate * LEAD_MS / 1000u;
    if (q >= lead * 4u) { /* the device stopped taking: this block is lost */
        s_dropped += n;
        return;
    }
    /* SDL can retain the resampler's tail even after running dry.
     * A nonzero queue alone therefore cannot prove a device lead.
     * Re-prime once per confirmed starvation, only while still low. */
    u32 gaps = audio_out_gaps(s_out, NULL);
    int drained = gaps != s_seen_gaps && q < lead / 4u;
    s_seen_gaps = gaps;
    if (!q || drained) {
        audio_out_rest(s_out);
        for (u32 left = lead - q, k; left; left -= k) audio_out_put(s_out, zero, (k = left < 32000u * LEAD_MS / 1000u ? left : 32000u * LEAD_MS / 1000u) * 4u);
        s_leads++;
    } else {
        audio_out_steer(s_out, q, lead);
    }
    audio_out_put(s_out, buf, n * 4u);
}

static s16 master_sample(s16 sample, float gain)
{
    s32 v = (s32)(sample * gain);
    return (s16)(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
}

/* One block group from guest memory to the outputs */
static void play(u32 addr, u32 bytes)
{
    static s16 buf[2u * 0x7FFFu * 8u];
    const u8 *p = gc_ram_read(addr, bytes);
    u32 n = bytes / 4u;
    if (!p || !n || gc_state_busy()) return;
    float gain = audio_stems_active() ? audio_stem_gain(AUDIO_MASTER) : 1;
    for (u32 i = 0; i < n; i++) {
        s16 r = (s16)(p[4 * i] << 8 | p[4 * i + 1]), l = (s16)(p[4 * i + 2] << 8 | p[4 * i + 3]);
        if (gain != 1) l = master_sample(l, gain), r = master_sample(r, gain);
        u32 m = (u32)(abs(l) > abs(r) ? abs(l) : abs(r));
        buf[2 * i] = l, buf[2 * i + 1] = r;
        if (m > s_peak) s_peak = m;
        if (m > 64u && s_loud++ == 0) s_first_frame = gc_frame_number();
        s_sum2 += (double)l * l + (double)r * r;
    }
    if (gc_rewind_test_clock)
        for (u32 i = 0; i < 2u * n; i++) gc_ai_proof_hash = (gc_ai_proof_hash ^ (u16)buf[i]) * 1099511628211ull;
    s_frames += n;
    if (qa_audio_on) qa_export_pcm(buf, n, s_rate);
    if (s_wav) fwrite(buf, 4, n, s_wav);
    if (s_out) to_device(buf, n);
}

/* AID: the block group starts; its interrupt if the game unmasked it */
static void block_start(void)
{
    u32 c = gc_reg(0x5036u, 2), addr = ((gc_reg(0x5030u, 2) & 0x3FFu) << 16 | gc_reg(0x5032u, 2)) & ~31u, bytes = (c & 0x7FFFu) * 32u;
    s_groups++;
    s_reloaded = 0;
    s_need = gc_dsp_frames() + 1u;
    s_blocks = bytes / 32u; /* the guest can already be programming a different length for the next group */
    /* DMA, not XFB, drives audio. Each 32-byte block holds eight stereo
     * frames. Both hardware rates divide 8 * GC_TB_HZ exactly. */
    unsigned carry = 0;
    u32 block_ticks = port_tick_samples(8u * GC_TB_HZ, s_rate, &carry);
    s_len_tb = bytes ? (u64)s_blocks * block_ticks : GC_TB_HZ / 200u;
    play(addr, bytes);
    gc_reg_set(0x500Au, gc_reg(0x500Au, 2) | 0x08u, 2);
    if (gc_reg(0x500Au, 2) & 0x10u) gc_irq_raise(GC_PI_DSP);
}

void gc_ai_dma_control(void)
{
    if (!(gc_reg(0x5036u, 2) & 0x8000u)) {
        if (s_on && s_out) audio_out_rest(s_out); /* the silence that follows is meant */
        s_on = 0;
        return;
    }
    if (s_on) {
        /* The SDK writes the length last, after both halves of the next buffer address. */
        s_reloaded = 1;
        return;
    }
    open_outputs();
    s_on = 1, s_starts++;
    s_due = gc_timebase();
    block_start(); /* enabling latches the first buffer immediately, even from inside an interrupt */
    s_due += s_len_tb;
}

void gc_ai_update(void)
{
    u64 now;
    if (!s_on) return;
    now = gc_timebase();
    while ((s64)(now - s_due) >= 0) {
        u32 csr = gc_reg(0x500Au, 2), mixed = gc_dsp_frames();
        /* An IRQ poll can run inside the AID handler. AX acknowledges AID and sends its list BEFORE
         * programming the other buffer. Latching in that interval replays the previous 5 ms. Even a
         * late poll must wait for the handler to finish. A masked AID has no producer to wait for. */
        if (csr & 0x10u) {
            if ((csr & 8u) || ((gc_dsp_ax || s_reloaded) && gc_irq_frame())) return;
            /* A movie can replace the mix callback with a CPU-fed PCM stream. A completed
             * DMA reload supplies the next group even when no more DSP lists arrive. */
            if (!s_reloaded && mixed && (s32)(mixed - s_need) < 0 && now - s_due <= GC_TB_HZ / 10u) return;
        }
        /* Bound catch-up after a host stall. Retain a device lead's worth of pending groups so an
         * underrun can refill, without bypassing the AID handshake or replaying the full pause. */
        if (now - s_due > GC_TB_HZ / 10u) {
            s_due = now - (s_out ? (u64)GC_TB_HZ * LEAD_MS / 1000u : 0u);
            s_skips++;
        }
        block_start();
        s_due += s_len_tb;
    }
}

u64 gc_ai_next_tb(void) { return s_on ? s_due : ~0ull; }

u32 gc_ai_blocks_left(void)
{
    u64 now = gc_timebase();
    if (!s_on || !s_len_tb || (s64)(s_due - now) <= 0) return 0;
    return (u32)((s_due - now) * s_blocks / s_len_tb);
}

void gc_ai_stats(u32 *gaps, u32 *skips, u32 *dropped)
{
    *gaps = s_out ? audio_out_gaps(s_out, NULL) : 0u, *skips = s_skips, *dropped = s_dropped;
}

void gc_ai_report(void)
{
    if (s_wav) {
        wav_header((u32)s_frames);
        fclose(s_wav);
        s_wav = NULL;
    }
    port_log("ai: %u DMA starts, %u block groups, %llu frames played (%.1f s at %u Hz), %llu not silent (%.1f%%, from game frame %u), "
             "peak %u, rms %.0f; %u resyncs; %s\n",
             s_starts, s_groups, (unsigned long long)s_frames, s_rate ? (double)s_frames / s_rate : 0.0, s_rate, (unsigned long long)s_loud,
             s_frames ? 100.0 * (double)s_loud / (double)s_frames : 0.0, s_first_frame, s_peak, s_frames ? sqrt(s_sum2 / (2.0 * (double)s_frames)) : 0.0,
             s_skips, s_out ? "to the sound device" : g_gfx.headless ? "headless: no sound device" : "no sound device");
    if (s_out) {
        u32 us = 0, gaps = audio_out_gaps(s_out, &us);
        port_log("ai: the device: %u gaps (%.1f ms of silence mid-sound), %u leads of %u ms, %u frames dropped, speed trim %+.3f %%\n", gaps,
                 us / 1000.0, s_leads, LEAD_MS, s_dropped, 100.0 * audio_out_trim(s_out));
    }
}

void gc_state_ai(GcState *s)
{
    GC_FIELD(gc_ai_proof_hash);
    GC_FIELD(s_on); GC_FIELD(s_reloaded); GC_FIELD(s_due); GC_FIELD(s_len_tb); GC_FIELD(s_rate); GC_FIELD(s_need);
    GC_FIELD(s_blocks);
}

void gc_ai_resync(void)
{
    if (!s_out) return;
    audio_out_clear(s_out);
    audio_out_ratio(s_out, 1.0f);
    /* The first restored block primes the normal lead before playback. */
}
