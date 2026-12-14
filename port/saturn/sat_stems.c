/* Player gains are fixed before the sound worker starts. Keep the driver's PCM
 * intact for silence detection and the CD transport running even when muted. */
#include "sat_stems.h"
#include "sat_scsp.h"
#include "sat_cd.h"
#include "sat_display.h"
#include "audio_stems.h"
#include <string.h>

static int cd, pcm, dsp, full;
static const char *wav;
static float music, direct, effects, movie;
static s16 sector[SAT_SECTOR / 2];

/* Only the combined WAV needs to bridge CD sectors and video frames. */
enum { SECTOR_SAMPLES = SAT_SECTOR / 2, CAPACITY = 76 * SECTOR_SAMPLES };
static s16 queue[CAPACITY];
static u32 pos, count;

int sat_stems_begin(void)
{
    audio_stems_begin();
    cd = audio_stem_register("cdda", "CD music", AUDIO_ADVANCED);
    pcm = audio_stem_register("scsp_pcm", "Sound effects and samples", AUDIO_ADVANCED);
    dsp = audio_stem_register("scsp_dsp", "Reverb and effects", AUDIO_ADVANCED);
    return cd >= 0 && pcm >= 0 && dsp >= 0;
}

int sat_stems_option(const char *arg, const char *value)
{
    if (!strcmp(arg, "--wav-mix") || !strcmp(arg, "--wav") || !strcmp(arg, "--audio-dump")) {
        if (!value) return -1;
        wav = value;
        full = !strcmp(arg, "--wav-mix");
        return 2;
    }
    return audio_stems_option(arg, value);
}

int sat_stems_finish(void)
{
    if (audio_stems_finish()) return 1;
    float master = audio_stem_gain(AUDIO_MASTER);
    float sfx = master * audio_stem_gain(AUDIO_SFX);
    music = master * audio_stem_gain(AUDIO_MUSIC) * audio_stem_gain(cd);
    direct = sfx * audio_stem_gain(pcm);
    effects = sfx * audio_stem_gain(dsp);
    movie = master * audio_stem_gain(AUDIO_VOICES);
    if (wav) sat_audio_wav(wav);
    return 0;
}

/* Optional startup preset. Attenuate the two host streams before
 * mixing them, without changing the guest's PCM or CD transport. */
void sat_stems_headroom(void)
{
    music *= 0.45f;
    direct *= 0.45f;
    effects *= 0.45f;
}

void sat_stems_output(int live)
{
    sat_effects_on = (live || full) && !sat_addons_retail() && effects != 0.0f;
}

static s16 clip(float v) { return (s16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

void sat_stems_movie(s16 *samples, u32 frames)
{
    if (movie != 1.0f)
        for (u32 i = 0; i < frames * 2u; ++i) samples[i] = clip(samples[i] * movie);
}

void sat_stems_flush(void) { pos = count = 0; }

const u8 *sat_stems_cd(const u8 *raw)
{
    if (music != 1.0f) {
        memcpy(sector, raw, sizeof sector);
        for (u32 i = 0; i < SECTOR_SAMPLES; ++i) sector[i] = clip(sector[i] * music);
        raw = (const u8 *)sector;
    }
    if (full) {
        sat_scsp_sync(); /* finish the previous blank before delivering this one's sectors */
        if (!count) { /* one sector of lead absorbs the 75 Hz to 50/60 Hz remainder */
            memset(queue, 0, sizeof sector);
            pos = 0;
            count = SECTOR_SAMPLES;
        }
        if (count <= CAPACITY - SECTOR_SAMPLES) {
            memcpy(queue + (pos + count) % CAPACITY, raw, sizeof sector);
            count += SECTOR_SAMPLES;
        }
    }
    return raw;
}

const s16 *sat_stems_scsp(const s16 *dry, u32 frames, int capture)
{
    static s16 mixed[SAT_AUDIO_FRAMES * 2];
    int wet = sat_effects_on && (!capture || full);
    int disc = capture && full;
    if (!wet && !disc && direct == 1.0f) return dry;
    for (u32 i = 0; i < frames * 2u; ++i) {
        float v = dry[i] * direct;
        if (wet) v += sat_effects_return[i] * effects;
        if (disc && count) {
            v += queue[pos];
            pos = (pos + 1u) % CAPACITY;
            count--;
        }
        mixed[i] = clip(v);
    }
    return mixed;
}
