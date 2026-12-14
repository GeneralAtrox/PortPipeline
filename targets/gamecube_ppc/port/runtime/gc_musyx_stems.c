/* Resolve MusyX sources while their original bank and stream identities are
 * still available. No hook ownership is needed, including with PCM overrides. */
#include <string.h>
#include "gc.h"
#include "audio_stems.h"

static int sequence, stream, effects, system_bank, aux[2], skies;
static u16 music_coef[16][16];
static u32 music_count;

void gc_stems_register(void)
{
    audio_stems_begin();
    if (!gc_musyx_lo) return;
    skies = gc_musyx_lo == 0x80266770u && gc_musyx_hi == 0x80286ee8u;
    sequence = audio_stem_register("musyx_sequence", "Sequenced music", AUDIO_ADVANCED);
    stream = audio_stem_register("musyx_stream", "Streamed audio", AUDIO_ADVANCED);
    effects = audio_stem_register("musyx_effects", "Effects banks", AUDIO_ADVANCED);
    if (skies) system_bank = audio_stem_register("musyx_system", "System and menu cues", AUDIO_ADVANCED);
    aux[0] = audio_stem_register("musyx_aux_a", "Aux A return", AUDIO_ADVANCED);
    aux[1] = audio_stem_register("musyx_aux_b", "Aux B return", AUDIO_ADVANCED);
}

s32 gc_stems_aux_gain(unsigned index)
{
    return (s32)(32768 * audio_stem_gain(aux[index]));
}

/* The same pair of ring buffers plays both music and speech. Match the
 * accelerator's ADPCM predictors against the disc's mNN_[lr].dsp headers.
 * Read only the small header at boot, outside the emulated DMA schedule. */
void gc_stems_boot(void)
{
    if (!skies || !audio_stems_active()) return;
    skies = !memcmp(gc_mem1, "GEAE8P", 6);
    if (!skies) return;
    u32 fst = rd32(0x80000038u), size = rd32(0x8000003cu);
    const u8 *table = gc_ram(fst, size);
    if (!table || size < 12) return;
    u32 n = rd32(fst + 8);
    if (n > size / 12) return;
    music_count = 0;
    for (u32 i = 1; i < n && music_count < 16; ++i) {
        u32 file = fst + i * 12, off = rd32(file);
        if (off >= size - 12 * n || size - 12 * n - off < 10) continue;
        const char *name = (const char *)table + 12 * n + off;
        if ((name[0] != 'm' && name[0] != 'M') || name[9] ||
            (_stricmp(name + 3, "_l.dsp") && _stricmp(name + 3, "_r.dsp"))) continue;
        u8 header[64];
        if (rd32(file + 8) < sizeof header || !gc_dvd_read(rd32(file + 4), header, sizeof header)) continue;
        for (u32 j = 0; j < 16; ++j)
            music_coef[music_count][j] = (u16)(header[28 + j * 2] << 8 | header[29 + j * 2]);
        music_count++;
    }
}

/* GEAE8P's bank loader keeps eleven records with the info file and /sound/
 * path. Its sample directory is chunk 2. dataGetSample reads 32-byte rows
 * from the registered directory. Check the actual ADPCM end, including loops,
 * so adjacent samples and recycled ARAM allocations remain distinct. */
static int bank_for(u32 end)
{
    u32 dirs = rd16(0x80347d12u);
    for (u32 i = 0; i < 11; ++i) {
        u32 bank = 0x80315120u + i * 60, info = rd32(bank);
        if (!info || !gc_ram(info, 6) || (s32)rd32(bank + 16) < 0) continue;
        u32 dir = info + 4u * rd16(info + 4);
        for (u32 j = 0; j < dirs && j < 128; ++j) {
            u32 entry = 0x80333430u + 12 * j;
            if (rd32(entry) != dir) continue;
            u32 count = rd16(entry + 8);
            if (!gc_ram(dir, 32 * count)) break;
            for (u32 k = 0; k < count; ++k) {
                u32 rec = dir + 32 * k, base = rd32(rec + 8);
                if (base >= GC_ARAM_SIZE || base * 2 > end) continue;
                u32 length = rd32(rec + 16) & 0xffffffu, span = rd32(rec + 24);
                u32 last = span ? rd32(rec + 20) + span - 1u : length;
                if (last > length || base * 2 + last / 14 * 16 + 2 + last % 14 != end) continue;
                const char *path = (const char *)gc_ram(bank + 20, 32);
                if (!_strnicmp(path, "/sound/m", 8)) return sequence;
                if (!_strnicmp(path, "/sound/s1", 9)) return system_bank;
                return effects;
            }
            break;
        }
    }
    return effects;
}

float gc_stems_voice_gain(u32 end, int streaming, int looping, const u16 *coef)
{
    if (streaming) {
        int bus = AUDIO_VOICES;
        for (u32 i = 0; i < music_count; ++i)
            if (!memcmp(coef, music_coef[i], sizeof music_coef[i])) { bus = AUDIO_MUSIC; break; }
        return audio_stem_gain(bus) * audio_stem_gain(stream);
    }
    int source = skies ? bank_for(end) : looping ? sequence : effects;
    return audio_stem_gain(source == sequence ? AUDIO_MUSIC : AUDIO_SFX) * audio_stem_gain(source);
}
