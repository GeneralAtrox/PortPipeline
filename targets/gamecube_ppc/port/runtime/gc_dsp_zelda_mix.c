/* JAudio's 80-sample voice mixer. Offsets are bytes in the big-endian 0x180-byte
 * VPB. The guest supplies the predictor pairs, pitch filters and pan law.
 * Nearest existing: gc_dsp.c handles AX's different ADPCM and output protocol.
 * Format reference: Dolphin DSPHLE/UCodes/Zelda.cpp (default GC protocol). */
#include "gc_rewind_internal.h"
#include "gc.h"
#include "gc_dsp_simd.h"
#include "base.h"
#include <string.h>

enum { FRAME = 80, AFC2 = 5, AFC4 = 9, PCM8 = 8, PCM16 = 16, STREAM = 33 };
static s16 s_table[640], s_coef[32];
static s32 s_mix[2][FRAME];
static u32 s_out[2], s_gain, s_bad, s_unsupported, s_afc, s_pcm, s_stream, s_wraps;

static s16 clamp16(s64 x)
{
    return (s16)(x < -32768 ? -32768 : x > 32767 ? 32767 : x);
}

static void load_table(s16 *dst, u32 addr, u32 count)
{
    if (!gc_ram(addr, count * 2u)) {
        memset(dst, 0, count * sizeof(*dst));
        s_bad++;
        return;
    }
    for (u32 i = 0; i < count; i++) dst[i] = (s16)rd16(addr + 2u * i);
}

void gc_zelda_tables(u32 table, u32 afc)
{
    load_table(s_table, table, 640);
    load_table(s_coef, afc, 32);
}

/* One 16-sample AFC block. The packed differences are signed, MSB first.
 * Decode from the start of the block even when a loop skips its first samples. */
static void decode(s16 *block, u32 addr, u32 format, s32 *last, s32 *prev)
{
    const u8 *p = gc_aram + addr;
    const s16 *coef = s_coef + 2u * (p[0] & 15u);
    u32 bits = format == AFC4 ? 4u : 2u;
    s32 scale = 1 << ((p[0] >> 4) + 4u - bits);
    for (u32 i = 0; i < 16u; i++) {
        u32 bit = i * bits;
        s32 delta = (s8)(p[1u + bit / 8u] << (bit & 7u)) >> (8u - bits);
        s64 pred = (s64)*last * coef[0] + (s64)*prev * coef[1];
        block[i] = clamp16((pred >> 11) + delta * scale);
        *prev = *last;
        *last = block[i];
    }
}

/* The DSP can stop between any two samples in a block. Keep the decoded
 * block and the next index in the VPB, including both predictor histories. */
static int aram_samples(u32 pb, u32 src, s16 *out, u32 n, int reset)
{
    int afc = src == AFC2 || src == AFC4;
    u32 end = rd32(pb + 0x114), loop = rd32(pb + 0x110), base = rd32(pb + 0x118);
    u32 pos = reset ? (afc ? 0u : rd32(pb + 0x68)) : end - rd32(pb + 0x74);
    u32 width = src == PCM16 ? 2u : 1u;
    s16 block[16] = {0};
    s32 last = 0, prev = 0;
    u32 used = 0;
    if (afc && !reset) {
        for (u32 i = 0; i < 16; i++) block[i] = (s16)rd16(pb + 0xb0 + 2 * i);
        last = block[15];
        prev = block[14];
    }
    for (u32 i = 0; i < n; i++) {
        int restart = pos >= end;
        if (restart) {
            if (!rd16(pb + 0x102) || loop >= end) break;
            pos = loop;
            last = (s16)rd16(pb + 0x104);
            prev = (s16)rd16(pb + 0x106);
        }
        u64 offset = afc ? (u64)(pos / 16u) * src : (u64)pos * width;
        if ((u64)base + offset + (afc ? src : width) > GC_ARAM_SIZE) {
            s_bad++;
            break;
        }
        u32 addr = base + (u32)offset;
        if (afc) {
            if (restart || !(pos & 15u)) decode(block, addr, src, &last, &prev);
            out[i] = block[pos & 15u];
        } else {
            out[i] = width == 1 ? (s16)((s8)gc_aram[addr] * 256)
                                : (s16)(gc_aram[addr] * 256 + gc_aram[addr + 1]);
        }
        pos++;
        used++;
    }
    if (afc) {
        for (u32 i = 0; i < 16; i++) wr16(pb + 0xb0 + 2 * i, (u16)block[i]);
        wr16(pb + 0x64, (u16)((16u - pos) & 15u));
        s_afc += used;
    } else {
        s_pcm += used;
    }
    wr32(pb + 0x70, base + (afc ? ((pos + 15u) / 16u) * src : pos * width));
    wr32(pb + 0x74, pos < end ? end - pos : 0);
    return used < n || (pos >= end && !rd16(pb + 0x102));
}

/* Stream cursors and ring lengths are in the high half of each VPB word.
 * The CPU refills the ring according to +6c. Never consume beyond the
 * requested stream length, including the final partial resampling frame. */
static int stream_samples(u32 pb, s16 *out, u32 n, int reset)
{
    u32 rem = rd32(pb + 0x74), ring = rd16(pb + 0x114), pos = rd16(pb + 0x68);
    u32 base = rd32(pb + (reset ? 0x118 : 0x70)), loop = rd32(pb + 0x110);
    if (!ring || pos > ring) { s_bad++; return 1; }
    if (n > rem) n = rem;
    for (u32 i = 0; i < n;) {
        if (pos == ring) {
            base = loop;
            pos = 0;
            s_wraps++;
        }
        if (!gc_ram(base, ring * 2u)) { s_bad++; return 1; }
        while (i < n && pos < ring) out[i++] = (s16)rd16(base + 2u * pos++);
    }
    s_stream += n;
    wr16(pb + 0x68, (u16)pos);
    wr16(pb + 0x6c, (u16)(pos == ring ? ring : ring - pos));
    wr32(pb + 0x70, base);
    if (rem != 0xffffffffu) wr32(pb + 0x74, rem - n);
    return rem == n;
}

static int render_voice(u32 pb, s16 *buf)
{
    u32 ratio = rd16(pb + 4), phase = rd16(pb + 0x60), src = rd16(pb + 0x100);
    int reset = rd16(pb + 8) != 0;
    if (rd16(pb + 0xc)) {
        for (u32 i = 0; i < FRAME; i++) buf[i] = (s16)rd16(pb + 0x66);
        return 0;
    }
    wr16(pb + 8, 0);
    if (src == 0 || src == 1 || src == 3 || src == 4 || src == 7 || (src >= 10 && src <= 12)) {
        u32 pattern = src == 4 ? 1u : src >= 11 ? src - 9u : 0u;
        for (u32 i = 0; i < FRAME; i++) {
            if (src == 1) buf[i] = (s16)phase;
            else if (src < 4) buf[i] = phase < (src ? 16384u : 32768u) ? 16384 : -16384;
            else buf[i] = s_table[256 + pattern * 64 + (phase >> 10)];
            phase = (phase + ratio / 2u) & 0xffffu;
        }
        wr16(pb + 0x60, (u16)phase);
        return 0;
    }
    /* 4.12 pitch, at most 1280 new samples plus the four-tap history. */
    s16 raw[1284] = {0};
    phase = reset ? 0 : phase & 4095u;
    u32 n = (phase + ratio * FRAME) >> 12;
    if (!reset) for (u32 i = 0; i < 4; i++) raw[i] = (s16)rd16(pb + 0x78 + i * 2);
    int done;
    if (src == STREAM) done = stream_samples(pb, raw + 4, n, reset);
    else if (src == AFC2 || src == AFC4 || src == PCM8 || src == PCM16)
        done = aram_samples(pb, src, raw + 4, n, reset);
    else { s_unsupported++; return 1; }
    for (u32 i = 0; i < FRAME; i++) {
        if (ratio >= 0x4000) {
            phase += ratio;
            buf[i] = raw[phase >> 12];
        } else {
            const s16 *taps = s_table + ((phase >> 6) & 63u) * 4u;
            /* PMADDWD can overflow on two -32768 * -32768 products.
             * Widen all four products before reducing in 64 bits. */
            __m128i a = _mm_loadl_epi64((const __m128i *)taps);
            __m128i b = _mm_loadl_epi64((const __m128i *)(raw + (phase >> 12)));
            __m128i prod = _mm_unpacklo_epi16(_mm_mullo_epi16(a, b), _mm_mulhi_epi16(a, b));
            __m128i sign = _mm_srai_epi32(prod, 31);
            __m128i halves = _mm_add_epi64(_mm_unpacklo_epi32(prod, sign), _mm_unpackhi_epi32(prod, sign));
            s64 sum = _mm_cvtsi128_si64(halves) + _mm_cvtsi128_si64(_mm_srli_si128(halves, 8));
            buf[i] = clamp16(sum >> 15);
            phase += ratio;
        }
    }
    for (u32 i = 0; i < 4; i++) wr16(pb + 0x78 + i * 2, (u16)raw[n + i]);
    wr16(pb + 0x60, (u16)(phase & 4095u));
    wr16(pb + 0x66, (u16)buf[FRAME - 1]);
    return done;
}

static void ramp(u32 channel, const s16 *buf, s32 from, s32 to)
{
    /* JAudio uses 80 samples, two full subframes and a 16-sample tail.
     * Signed division here must truncate toward zero, including fades. */
    for (s32 i = 0; i < FRAME; i += 4) {
        s16 gains[4];
        for (s32 j = 0; j < 4; j++) gains[j] = (s16)(from + (to - from) * (i + j) / FRAME);
        __m128i a = _mm_loadl_epi64((const __m128i *)(buf + i));
        __m128i b = _mm_loadl_epi64((const __m128i *)gains);
        __m128i prod = _mm_unpacklo_epi16(_mm_mullo_epi16(a, b), _mm_mulhi_epi16(a, b));
        s32 *dst = s_mix[channel] + i;
        dsp_store(dst, _mm_add_epi32(dsp_load(dst), _mm_srai_epi32(prod, 15)));
    }
}

int gc_zelda_voice(u32 pb)
{
    s16 buf[FRAME];
    int end = rd16(pb + 0x10a) != 0;
    int done = render_voice(pb, buf);
    if (rd16(pb + 0x58)) {
        u32 xy = rd16(pb + 0x50), x = (xy >> 8) & 127u, y = xy & 127u;
        s32 from = (s16)rd16(pb + 0x54), to = end ? 0 : (s16)rd16(pb + 0x56);
        for (u32 c = 0; c < 2; c++) {
            s32 pan = (s_table[512 + (c ? x : 127 - x)] * s_table[512 + 127 - y]) >> 16;
            ramp(c, buf, (from * pan) >> 16, (to * pan) >> 16);
        }
        wr16(pb + 0x54, (u16)to);
    } else {
        for (u32 a = pb + 0x10; a < pb + 0x40; a += 8) {
            u32 id = rd16(a);
            if (!id) continue;
            s32 from = (s16)rd16(a + 4), to = end ? 0 : (s16)rd16(a + 2);
            if (id == 0xd00 || id == 0xd60) ramp(id == 0xd60, buf, from, to);
            wr16(a + 4, (u16)to);
        }
    }
    return done || end;
}

void gc_zelda_output(u32 left, u32 right, u32 gain)
{
    s_out[0] = left;
    s_out[1] = right;
    s_gain = gain;
    memset(s_mix, 0, sizeof s_mix);
}

/* JAudio interleaves these planar buffers itself before it programs AI DMA. */
void gc_zelda_finish(void)
{
    if (gc_ram(s_out[0], FRAME * 2) && gc_ram(s_out[1], FRAME * 2)) {
        for (u32 i = 0; i < FRAME; i++) {
            s32 l = (s32)(((s64)s_mix[0][i] * s_gain) >> 12);
            s32 r = (s32)(((s64)s_mix[1][i] * s_gain) >> 12);
            gc_dsp_limit(&l, &r);
            wr16(s_out[0] + 2 * i, (u16)l);
            wr16(s_out[1] + 2 * i, (u16)r);
        }
    } else s_bad++;
    s_out[0] += FRAME * 2;
    s_out[1] += FRAME * 2;
    memset(s_mix, 0, sizeof s_mix);
}

void gc_zelda_mix_report(void)
{
    port_log("dsp zelda mix: %u AFC, %u ARAM PCM, %u stream samples, %u wraps, %u bad ranges, %u unknown formats\n",
             s_afc, s_pcm, s_stream, s_wraps, s_bad, s_unsupported);
}

void gc_state_dsp_zelda_mix(GcState *s)
{
    GC_FIELD(s_table); GC_FIELD(s_coef); GC_FIELD(s_mix); GC_FIELD(s_out); GC_FIELD(s_gain);
}
