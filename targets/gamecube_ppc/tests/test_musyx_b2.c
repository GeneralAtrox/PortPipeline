/* Guest-visible big-endian bytes, search ABI and actual DSP voice mixing. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gc_musyx_dsp.c"

#define DIR 0x80333430u
#define COUNT 0x80347d12u
#define KEY 0x80338630u
#define FOUND 0x80347cf0u
#define HEADER 0x80347cecu
#define BANK 0x80315120u
#define REC 0x80008020u
#define INFO 0x80004000u
#define PB 0x80001000u

static u8 ram[0x350000], aram_data[0x1000];
u8 *gc_aram = aram_data;
u32 gc_sp = 0x80010000u;
static u32 searches;
const u32 gc_musyx_lo = 0;
GcSampleFn gc_dsp_sample_hook;
void gc_b2_data_get_sample(const TcArgs *a, GcRet *o);
#ifdef GC_B2_PCM
void gc_b2_pcm_data_get_sample(const TcArgs *a, GcRet *o);
#define SAMPLE gc_b2_pcm_data_get_sample
#else
#define SAMPLE gc_b2_data_get_sample
#endif

u8 *gc_ram(u32 a, u32 n)
{
    assert(a >= 0x80000000u && a - 0x80000000u + n <= sizeof ram);
    return ram + (a - 0x80000000u);
}
const u8 *gc_ram_read(u32 a, u32 n) { return gc_ram(a, n); }
u8 rd8(u32 a) { return *gc_ram(a, 1); }
u16 rd16(u32 a) { return g16(gc_ram(a, 2)); }
u32 rd32(u32 a) { return g32(gc_ram(a, 4)); }
void wr8(u32 a, u8 v) { *gc_ram(a, 1) = v; }
void wr16(u32 a, u16 v) { wr8(a, (u8)(v >> 8)); wr8(a + 1, (u8)v); }
void wr32(u32 a, u32 v) { p32(gc_ram(a, 4), v); }

u32 tc_call(u32 target, const TcArgs *a)
{
    assert(gc_sp == 0x8000ffe0u && target == 0x80283374u);
    assert(a->r[0] == KEY && a->r[1] == rd32(DIR + searches * 12));
    assert(a->r[2] == 2 && a->r[3] == 32 && a->r[4] == 0x8027382cu);
    searches++;
    for (u32 i = 0; i < a->r[2]; ++i) {
        u32 row = a->r[1] + i * 32;
        if (rd16(row) == rd16(KEY)) return row;
    }
    return 0;
}

const char *host_data_folder(void) { return "."; }
FILE *port_fopen(const char *path, const char *mode)
{
    FILE *f = NULL;
    assert(!strcmp(path, "./game-addons/high-res-audio/samples.bin"));
    return fopen_s(&f, "samples.bin", mode) ? NULL : f;
}
s32 gc_stems_aux_gain(unsigned index) { (void)index; return 32768; }
void gc_dsp_limit(s32 *left, s32 *right) { (void)left; (void)right; }
void port_log(const char *fmt, ...) { (void)fmt; }
float gc_stems_voice_gain(u32 end, int stream, int loop, const u16 *coef)
{
    (void)end; (void)stream; (void)loop; (void)coef;
    return 1;
}

#ifdef B2_REFERENCE
/* Compile the unmodified verified source with 32-bit pointers. Translate
 * addresses only at the boundary between its structs and guest RAM. */
#include "verified.c"
static SampleEntry entries[2][2];
SampleBank dataSmpSDirs[SAMPLE_BANKS];
u16 dataSmpSDirNum;
SampleEntry gSampleSearchKey, *gFoundSample;
SampleHeader *gFoundSampleHeader;

s32 smpcmp(void *left, void *right)
{
    return (int)((SampleEntry *)left)->id - ((SampleEntry *)right)->id;
}
void *sndBSearch(void *key, void *rows, s32 count, s32 size, CompareEntries compare)
{
    assert(size == 32 && count == 2);
    SampleEntry *first = rows;
    return !compare(key, first + 1) ? first + 1 : !compare(key, first) ? first : NULL;
}

static void compare_reference(const GcRet *o)
{
    SampleInfo result;
    memset(&result, 0xa5, sizeof result);
    dataSmpSDirNum = rd16(COUNT);
    for (u32 i = 0; i < 2; i++) {
        u32 row = rd32(DIR + 12 * i) + 32;
        dataSmpSDirs[i].entries = entries[i];
        dataSmpSDirs[i].count = 2;
        entries[i][1] = (SampleEntry){rd16(row), rd16(row + 2), 0, (void *)rd32(row + 8),
            {rd32(row + 12), rd32(row + 16), rd32(row + 20), rd32(row + 24)}, rd32(row + 28)};
    }
    assert((u32)dataGetSample(74, &result) == o->r3);
    assert(gSampleSearchKey.id == rd16(KEY));
    if (o->r3) return;
    assert(gFoundSample == &entries[1][1] && gFoundSampleHeader == &gFoundSample->header);
    u32 coeff = (u32)result.coefficients;
    if (coeff != 0xa5a5a5a5u) coeff = coeff - (u32)entries[1] + REC - 32;
    assert(result.pitch_info == rd32(INFO) && (u32)result.aram_address == rd32(INFO + 4));
    assert(coeff == rd32(INFO + 8) && result.start == rd32(INFO + 12));
    assert(result.length == rd32(INFO + 16) && result.loop_start == rd32(INFO + 20));
    assert(result.loop_length == rd32(INFO + 24) && result.format == rd8(INFO + 28));
}
#endif

static void check(u32 i)
{
    u32 banks = i % 3, length = (43577 * i) & 0xffffff, format = (i >> 3) & 255;
    u32 offset = i & 1 ? 0x170u : 0, found = (i & 2) ? REC : 0;
    int success = banks == 2 && found && !(i & 4);
    TcArgs a = {{0x9876004au, INFO}, {0}, {0}, {0}};
    GcRet o = {0};
    u8 expected[32];
    memset(expected, 0xa5, 32);
    memset(gc_ram(INFO, 32), 0xa5, 32);
    wr16(COUNT, (u16)banks);
    wr32(FOUND, 0xdeadbeef);
    wr32(HEADER, 0x12345678);
    wr16(REC, found ? 74 : 75);
    wr16(REC + 2, (u16)(i & 4 ? 0xffff : 1));
    wr32(REC + 12, i * 91);
    wr32(REC + 16, format << 24 | length);
    wr32(REC + 20, i);
    wr32(REC + 24, i * 2);
    wr32(REC + 28, offset);
    searches = 0;
    SAMPLE(&a, &o);
    assert(o.kind == 1 && o.r3 == (success ? 0u : ~0u) && gc_sp == 0x80010000u);
    assert(searches == banks && rd16(KEY) == 74);
    assert(rd32(FOUND) == (banks == 0 ? 0xdeadbeef : banks == 1 ? REC - 0x1000 : found));
    assert(rd32(HEADER) == (success ? REC + 12 : 0x12345678));
    if (success) {
        p32(expected, i * 91);
        p32(expected + 4, 0x100);
        if (offset) p32(expected + 8, REC - 32 + offset);
        p32(expected + 12, 0);
        p32(expected + 16, length);
        p32(expected + 20, i);
        p32(expected + 24, i * 2);
        expected[28] = (u8)format;
    }
    assert(!memcmp(expected, gc_ram(INFO, 32), 32));
#ifdef B2_REFERENCE
    compare_reference(&o);
#endif
}

static void check_dsp(void)
{
    TcArgs a = {{74, INFO}, {0}, {0}, {0}};
    GcRet o = {0};
    wr16(COUNT, 2);
    wr16(REC, 74);
    wr16(REC + 2, 1);
    wr32(REC + 16, 15);
    wr32(REC + 20, 0);
    wr32(REC + 24, 14);
    wr32(BANK, 0x80007fe0u);
    wr16(0x80007fe4u, 8);
    memcpy(gc_ram(BANK + 20, 14), "/sound/M1.snd", 14);
    searches = 0;
    SAMPLE(&a, &o);
    assert(!o.r3 && rd32(INFO + 16) == 15 && rd32(INFO + 24) == 14);
    wr16(PB + 2 * P_STATE, 1);
    wr16(PB + 2 * P_SRCSEL, 2);
    wr16(PB + 2 * P_LOOPFLAG, 1);
    wr16(PB + 2 * P_MIX, 32767);
    wr16(PB + 2 * P_VE, 32767);
    wr32(PB + 2 * P_CURADDR, 0x202);
    wr32(PB + 2 * P_LOOPADDR, 0x202);
    wr32(PB + 2 * P_ENDADDR, 0x20f);
    voice(PB);
    assert(!rd16(PB + 2 * P_YN1) && !rd16(PB + 2 * P_YN2));
    assert(rd32(PB + 2 * P_CURADDR) == 0x208);
#ifdef GC_B2_PCM
    assert(s_main.v[0][2] == 9998 && s_main.v[0][3] == -10000);
    assert(s_main.v[0][16] == 9998);
    GcPcmOverride out = {0};
    assert(!gc_b2_pcm_sample(0x202, 0x210, &out));
    wr16(REC + 2, 0xffff);
    assert(!gc_b2_pcm_sample(0x202, 0x20f, &out));
    wr16(REC + 2, 1);
    assert(gc_b2_pcm_sample(0x202, 0x20f, &out) && out.count == 14);
    gc_native_c_reset();
    assert(!gc_b2_pcm_sample(0x202, 0x20f, &out));
    puts("PCM16 override, loop, decoder history, unload and reset passed");
#else
    assert(!s_main.v[0][2] && !s_main.v[0][3]);
    puts("Retail ADPCM fallback passed");
#endif
}

int main(void)
{
    wr32(DIR, REC - 32 - 0x1000);
    wr32(DIR + 12, REC - 32);
    wr16(DIR + 8, 2);
    wr16(DIR + 20, 2);
    wr16(REC - 0x1000, 74);
    wr16(REC - 0x1000 + 2, 0xffff);
    wr32(REC + 8, 0x100);
    for (u32 i = 0; i < 12288; ++i) check(i);
    puts("12288 MusyX lookup vectors matched");
    check_dsp();
    return 0;
}
