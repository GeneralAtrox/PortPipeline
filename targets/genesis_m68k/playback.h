/* The emulation thread produces interleaved 48 kHz samples. */
#include "audio/audio.h"
static GenAudio *board;
static u64 pairs, changes, energy;
static u32 pcm_hash;
static s16 previous[2];

#if defined(PLAY) && !defined(GEN_HOST)
#include <mmsystem.h>
enum { BLOCKS = 6, PAIRS = 800 };
static HWAVEOUT device;
static WAVEHDR headers[BLOCKS];
static s16 samples[BLOCKS][PAIRS*2];
static int block, used;

static void close_device(void)
{
    if (!device) return;
    waveOutReset(device);
    for (int i=0; i<BLOCKS; i++)
        if (headers[i].dwFlags & WHDR_PREPARED)
            waveOutUnprepareHeader(device, &headers[i], sizeof(WAVEHDR));
    waveOutClose(device);
    device = NULL;
}

static void open_device(void)
{
    WAVEFORMATEX fmt = {WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0};
    if (waveOutOpen(&device, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL)) {
        device = NULL;
        fprintf(stderr, "No stereo playback device available\n");
        return;
    }
    for (int i=0; i<BLOCKS; i++) {
        headers[i].lpData = (LPSTR)samples[i];
        headers[i].dwBufferLength = sizeof samples[i];
        if (waveOutPrepareHeader(device, &headers[i], sizeof(WAVEHDR))) {
            close_device();
            return;
        }
    }
}
#endif

static void pcm(void *user, s16 l, s16 r)
{
    (void)user;
    pairs++;
    energy += abs(l) + abs(r);
    changes += l != previous[0] || r != previous[1];
    previous[0] = l;
    previous[1] = r;
    pcm_hash = pcm_hash*16777619u ^ ((u32)(u16)l << 16 | (u16)r);
#ifdef GEN_HOST
    genesis_sample(l, r);
#elif defined(PLAY)
    if (!device || (headers[block].dwFlags & WHDR_INQUEUE)) return;
    samples[block][used++] = l;
    samples[block][used++] = r;
    if (used == PAIRS*2) {
        if (waveOutWrite(device, &headers[block], sizeof(WAVEHDR))) close_device();
        block = (block+1)%BLOCKS;
        used = 0;
    }
#endif
}

static void close_audio(void)
{
#if defined(PLAY) && !defined(GEN_HOST)
    close_device();
#endif
    gen_audio_destroy(board);
}

static int sound_address(u32 a)
{
    return (a >> 16) == 0xa0 || a == 0xa11100 || a == 0xa11200;
}
