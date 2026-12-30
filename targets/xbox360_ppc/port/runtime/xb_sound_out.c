/* The kit's sound output: one tick's mix (44100 Hz, stereo, 16 bit) to the base's output, base/audio_out.c, and to a WAV file with XB_WAV=FILE, which is how
 * a headless or fixed-clock run is checked: no device is opened there, unless SDL_AUDIO_DRIVER=dummy asks for the silent one. The device's volume is the base's; the WAV file is never scaled.
 *
 * Nearest existing: port/saturn/sat_audio.c (the same output and WAV file; it is that console's, and this kit stands on its own mixer). */
#include <windows.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xb.h"
#include "xb_rate.h"
#include "xb_game.h"
#include "audio_out.h"
#include "present.h"
#include "xb_audio_stems.h"
#include "xb_peak.h"
#include "xb_dropout.h"

XbAudioGains xb_audio;
static int s_xma, s_pcm, s_front, s_centre, s_surround;

void xb_audio_begin(void)
{
    audio_stems_begin();
    s_xma = audio_stem_register("xaudio_xma", "Compressed game sounds", AUDIO_ADVANCED);
    s_pcm = audio_stem_register("xaudio_pcm", "Uncompressed cues", AUDIO_ADVANCED);
    s_front = audio_stem_register("xaudio_front", "Front left and right", AUDIO_ADVANCED);
    s_centre = audio_stem_register("xaudio_center", "Centre channel", AUDIO_ADVANCED);
    s_surround = audio_stem_register("xaudio_surround", "Surround channels", AUDIO_ADVANCED);
}

int xb_audio_finish(void)
{
    if (audio_stems_finish()) return 1;
    xb_audio.master = audio_stem_gain(AUDIO_MASTER);
    xb_audio.music = audio_stem_gain(AUDIO_MUSIC);
    xb_audio.effects = audio_stem_gain(AUDIO_SFX);
    xb_audio.voices = audio_stem_gain(AUDIO_VOICES);
    xb_audio.xma = audio_stem_gain(s_xma);
    xb_audio.pcm = audio_stem_gain(s_pcm);
    xb_audio.front = audio_stem_gain(s_front);
    xb_audio.centre = audio_stem_gain(s_centre);
    xb_audio.surround = audio_stem_gain(s_surround);
    return 0;
}

enum { RATE = XB_SOUND_RATE, MAX_FRAMES = RATE / 30, QUEUE_FRAMES = 8 * (RATE / 60) };

static AudioOut *s_out;
static FILE *s_wav;
static u32 s_wav_rate = RATE, s_wav_frames, s_mixed, s_dropped;

static void wav_header(u32 frames)
{
    u32 bytes = frames * 4u;
    u32 v[] = {36u + bytes, s_wav_rate, s_wav_rate * 4u, bytes};
    fseek(s_wav, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, s_wav);
    fwrite(&v[0], 4, 1, s_wav);
    fwrite("WAVEfmt \x10\0\0\0\x01\0\x02\0", 1, 16, s_wav);
    fwrite(&v[1], 4, 2, s_wav);
    fwrite("\x04\0\x10\0" "data", 1, 8, s_wav);
    fwrite(&v[3], 4, 1, s_wav);
}

/* A driver callback can still be running when the main thread closes the WAV.
 * Serialise the complete header rewrite with frame writes and reject late submissions. */
static SRWLOCK s_output_lock = SRWLOCK_INIT;
static int s_closed;

typedef struct { double peak, input, output; u64 over, clipped, repaired; } Downmix;
static Downmix s_downmix;
static u32 s_driver_frames;

static int submit_mix(const s16 *out, u32 frames, u32 rate, const Downmix *stats)
{
    static int opened;
    AcquireSRWLockExclusive(&s_output_lock);
    if (s_closed) {
        ReleaseSRWLockExclusive(&s_output_lock);
        return 0;
    }
    if (!opened) {
        const char *wav = getenv("XB_WAV");
        opened = 1;
        s_wav_rate = rate;
        if (wav && !fopen_s(&s_wav, wav, "wb")) wav_header(0);
        const char *driver = getenv("SDL_AUDIO_DRIVER"); /* a headless run asks for a silent device, so a scene bundle has its sound */
        if (!g_gfx.headless || (driver && !strcmp(driver, "dummy"))) {
            s_out = audio_out_open(rate);
            if (s_out) audio_out_start(s_out);
        }
    }
    if (stats) {
        s_driver_frames += frames;
        s_downmix.peak = fmax(s_downmix.peak, stats->peak);
        s_downmix.input = fmax(s_downmix.input, stats->input);
        s_downmix.output = fmax(s_downmix.output, stats->output);
        if (s_driver_frames % (256u * 1875u) == 0)
            port_log("audio %u frames, guest channel peak %.3f, stereo PCM peak %.5f\n",
                     s_driver_frames / 256u, s_downmix.input, s_downmix.output);
        s_downmix.repaired += stats->repaired;
        s_downmix.over += stats->over;
        s_downmix.clipped += stats->clipped;
    } else s_mixed += frames;
    if (s_wav) s_wav_frames += (u32)fwrite(out, 4, frames, s_wav);
    ReleaseSRWLockExclusive(&s_output_lock);
    return s_out != NULL;
}

/* One tick's sound, from the tick's end */
void xb_sound_tick(void)
{
    static s32 mix[MAX_FRAMES * 2];
    static s16 out[MAX_FRAMES * 2];
    static unsigned carry, hz;
    if (!xb_sound_up()) return;
    if (hz != xb_target_hz()) hz = xb_target_hz(), carry = 0;
    unsigned frames = xb_tick_samples(RATE, &carry);
    memset(mix, 0, frames * 2 * sizeof *mix);
    xb_sound_mix(mix, frames);
    for (unsigned i = 0; i < frames * 2; i++) {
        double value = mix[i];
        if (xb_audio.master != 1) value *= xb_audio.master;
        out[i] = (s16)(value > 32767 ? 32767 : value < -32768 ? -32768 : value);
    }
    if (!submit_mix(out, frames, RATE, NULL)) return;
    if (audio_out_queued(s_out) >= QUEUE_FRAMES * 4u) {
        s_dropped += frames;   /* the device is behind: this tick's sound is lost */
        return;
    }
    audio_out_put(s_out, out, frames * 4u);
}

/* A game with its own mixer (Too Human) gives the console's audio driver a frame on the driver's clock instead: 256 samples at 48 kHz for each of six
 * channels, one channel after the other (front left, front right, centre, low frequency, back left, back right), as big-endian floats. It is mixed down
 * to stereo for the same output and WAV file, which then run at 48 kHz. A game that uses XACT has no driver client, so the two never meet */
enum { DRIVER_RATE = 48000, DRIVER_FRAMES = 256, DRIVER_QUEUE = DRIVER_RATE / 10 };
static u32 s_underruns;   /* s_underruns: frames put when the device had played everything: a gap, heard as a click */
void xb_sound_stats(XbSoundStats *o)
{
    AcquireSRWLockShared(&s_output_lock);
    *o = (XbSoundStats){s_downmix.over, s_downmix.clipped, s_downmix.repaired, s_downmix.peak, s_underruns, s_dropped};
    ReleaseSRWLockShared(&s_output_lock);
}

void xb_sound_driver_frame(u32 samples)
{
    static s16 out[DRIVER_FRAMES * 2];
    static double gain;
    double mix[DRIVER_FRAMES * 2];
    Downmix stats = {0};
    float ch[6];
    const float centre_gain = xb_audio.centre * xb_audio.voices;
    for (unsigned i = 0; i < DRIVER_FRAMES; i++) {
        for (unsigned c = 0; c < 6; c++) {
            u32 w = rd32(samples + 4u * (c * DRIVER_FRAMES + i));
            memcpy(&ch[c], &w, 4);
            if (!_finite(ch[c])) ch[c] = 0;
            if (fabs(ch[c]) > stats.input) stats.input = fabs(ch[c]);
        }
        /* A driver submission has no cue names. The centre feed is the
         * dialogue bus where present, and may also carry other sounds. */
        if (xb_audio.front != 1) {
            ch[0] *= xb_audio.front;
            ch[1] *= xb_audio.front;
        }
        if (centre_gain != 1) ch[2] *= centre_gain;
        if (xb_audio.surround != 1) {
            ch[4] *= xb_audio.surround;
            ch[5] *= xb_audio.surround;
        }
        /* Mix centre and surrounds at -3 dB relative to the fronts. LFE is omitted. */
        double l = ch[0] + 0.70710678 * ((double)ch[2] + ch[4]);
        double r = ch[1] + 0.70710678 * ((double)ch[2] + ch[5]);
        if (xb_audio.master != 1) {
            l *= xb_audio.master;
            r *= xb_audio.master;
        }
        double peak = fmax(fabs(l), fabs(r));
        stats.peak = fmax(stats.peak, peak);
        stats.over += (fabs(l) > 1.0) + (fabs(r) > 1.0);
        mix[2 * i] = l * 0.25;
        mix[2 * i + 1] = r * 0.25;
    }
    stats.repaired = repair_dropouts(mix, DRIVER_FRAMES);
    PeakRamp ramp = peak_ramp(gain, stats.peak * 0.25, DRIVER_RATE);
    for (unsigned i = 0; i < DRIVER_FRAMES; i++) {
        double scale = peak_next(&ramp);
        for (unsigned c = 2 * i; c < 2 * i + 2; ++c) {
            out[c] = (s16)(peak_protect(mix[c] * scale) * 32767.0);
            stats.output = fmax(stats.output, fabs((double)out[c]) / 32767.0);
        }
        stats.clipped += (abs(out[2 * i]) == 32767) + (abs(out[2 * i + 1]) == 32767);
    }
    gain = ramp.gain;
    if (!submit_mix(out, DRIVER_FRAMES, DRIVER_RATE, &stats)) return;
    if (audio_out_queued(s_out) >= DRIVER_QUEUE * 4u) {
        s_dropped += DRIVER_FRAMES;   /* the device is behind: this frame's sound is lost */
        return;
    }
    /* Deliberate silence while accelerated and the first refill are not underruns. */
    static int muted;
    int fast = port_speed_rate() > 1u;
    if (!fast && !muted && !audio_out_queued(s_out) && s_driver_frames > DRIVER_QUEUE) s_underruns++;
    muted = fast;
    if (s_driver_frames % (DRIVER_FRAMES * 1875u) == 0)   /* every 10 s */
        port_log("sound: %u underruns so far (the device ran dry), %u frames dropped\n", s_underruns, s_dropped);
    audio_out_put(s_out, out, DRIVER_FRAMES * 4u);
}

void xb_sound_close(void)
{
    u32 pcm, xma;
    AcquireSRWLockExclusive(&s_output_lock);
    s_closed = 1;
    if (s_wav) {
        wav_header(s_wav_frames);
        fclose(s_wav);
        s_wav = NULL;
    }
    ReleaseSRWLockExclusive(&s_output_lock);
    xb_sound_counts(&pcm, &xma);
    port_log("sound: %u frames mixed, %u dropped because the device queue was full; %u PCM cues and %u XMA cues played\n", s_mixed, s_dropped, pcm, xma);
    if (s_out) {
        u32 us = 0, gaps = audio_out_gaps(s_out, &us);
        port_log("sound: %u device gaps (it played silence mid-sound), %u us missing\n", gaps, us);
    }
    if (s_driver_frames) {
        port_log("sound: %u frames of the game's own mix (48 kHz) went to the output, %u underruns\n", s_driver_frames, s_underruns);
        port_log("sound: stereo PCM peak %.6f after protection, %llu short dropout samples repaired\n", s_downmix.output, s_downmix.repaired);
        port_log("sound: stereo downmix peak %.3f, %llu samples over full scale before the 0.25 headroom, %llu full-scale output samples\n",
                 s_downmix.peak, (unsigned long long)s_downmix.over, (unsigned long long)s_downmix.clipped);
    }
#ifdef XB_XMA_WINDOW
    xb_xma_report();
#endif
}
