#ifndef GENESIS_AUDIO_H
#define GENESIS_AUDIO_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct GenAudio GenAudio;
typedef struct GenStemMix {
    float master, fm[6], dac, psg[4];
} GenStemMix;
/* Optional host output controls. Null keeps the native chip path. */
void gen_audio_configure(const GenStemMix *mix);
typedef void (*GenPcm)(void *user, int16_t left, int16_t right);
typedef struct GenAudioStats {
    uint64_t z80_ticks, bank_reads, fm_writes, dac_writes, psg_writes, samples;
    uint64_t bank_waits, irq_acks;
} GenAudioStats;

/* Borrow a linear cartridge and 64 KiB work RAM for the instance lifetime.
   The optional synchronous sink receives 48000 stereo frames per second. */
GenAudio *gen_audio_create(const uint8_t *rom, uint32_t length, uint8_t *ram,
                           int pal, GenPcm sink, void *user);
void gen_audio_destroy(GenAudio *audio);
GenAudioStats gen_audio_stats(const GenAudio *audio);
/* Absolute 24-bit 68000 byte addresses. BUSREQ and RESET use the even byte. */
uint8_t gen_audio_read(GenAudio *audio, uint32_t addr);
void gen_audio_write(GenAudio *audio, uint32_t addr, uint8_t value);
/* Returns 68000 clocks stolen by Z80 cartridge fetches. */
uint32_t gen_audio_advance(GenAudio *audio, uint32_t master_clocks);
void gen_audio_vblank(GenAudio *audio, int accelerated);
uint32_t gen_audio_irq_ticks(const GenAudio *audio);
void gen_audio_mute(GenAudio *audio, int muted);
void gen_audio_mix_state(GenAudio *audio, int64_t state[4], int load);
void gen_audio_load_legacy_mix(GenAudio *audio, const int64_t state[4]);
uint32_t gen_audio_state(GenAudio *audio, void *data, uint32_t size, int load);

#ifdef __cplusplus
}
#endif
#endif
