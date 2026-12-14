/* SCSP effect returns. The 68000 supplies the mix routing, 128-step program,
 * coefficients and delay addresses. Execute on a private delay line so a
 * presentation option never writes to guest RAM or changes a save state.
 * The CD input goes straight to the host, so external DSP inputs are silent.
 * Register map: Saturn SCSP User's Manual, chapters 4-5. Instruction fields
 * cross-checked with MAME's SCSPDSP (src/devices/sound/scspdsp.cpp). */
#include <math.h>
#include <string.h>
#include "sat_stems.h"
#include "sat_scsp.h"

int sat_effects_on;
float sat_effects_return[SAT_AUDIO_FRAMES * 2];
static u32 offset, cursor, steps;
static s32 temp[128], memory[32], bus[16][16];
static u16 delay[65536];
static u8 program[1024];

static u32 word(u32 addr)
{
    return ((u32)sat_scsp_regs[addr] << 8) | sat_scsp_regs[addr + 1];
}

void sat_effects_reset(void)
{
    cursor = 0;
    memset(memory, 0, sizeof memory);
    memset(temp, 0, sizeof temp);
    for (u32 i = 0; i < 65536; ++i) delay[i] = 0x6000; /* packed silence */
}

void sat_effects_frame(void)
{
    offset = 0;
    if (sat_effects_on) memset(sat_effects_return, 0, sizeof sat_effects_return);
}

int sat_effects_begin(u32 n)
{
    if (memcmp(program, sat_scsp_regs + 0x800, sizeof program)) {
        memcpy(program, sat_scsp_regs + 0x800, sizeof program);
        u32 end = sizeof program;
        while (end && !program[end - 1]) --end;
        steps = (end + 7u) / 8u;
        sat_effects_reset();
    }
    if (!steps) {
        offset += n;
        return 0;
    }
    memset(bus, 0, n * sizeof bus[0]);
    return 1;
}

void sat_effects_send(u32 channel, u32 i, float sample)
{
    u32 route = word(channel * 32 + 0x14), level = route & 7u;
    if (level) bus[i][(route >> 3) & 15u] += (s32)(sample * (float)(1u << level)) >> 7;
}

/* Keep the low bits of a signed fixed-point value with the indicated sign bit. */
static s32 wrap(s32 v, u32 sign)
{
    return (s32)(((u32)v & (2 * sign - 1)) ^ sign) - (s32)sign;
}

/* Delay words have a sign, four bits of leading sign count and eleven
 * fraction bits. At exponent 12 there is no implicit leading transition. */
static u16 encode(s32 v)
{
    u32 bits = (u32)v, exponent = 0;
    while (exponent < 12 && !((bits ^ (bits >> 1)) & 0x400000u)) {
        ++exponent;
        if (exponent < 12) bits <<= 1;
    }
    return (u16)((v < 0 ? 0x8000u : 0u) | (exponent << 11) | ((bits >> 11) & 2047u));
}

static s32 decode(u16 bits)
{
    u32 exponent = (bits >> 11) & 15u;
    s32 v = (s32)(bits & 2047u) - (bits & 0x8000u ? 2048 : 0);
    if (exponent >= 12) return v;
    return (v + (v < 0 ? -2048 : 2048)) * (s32)(1u << (11 - exponent));
}

static s32 shift_output(s32 acc, u32 mode)
{
    if (mode == 1 || mode == 2) acc *= 2;
    if (mode >= 2) return wrap(acc, 0x800000u);
    return acc > 8388607 ? 8388607 : acc < -8388608 ? -8388608 : acc;
}

static u32 delay_address(u32 control, u32 arg, u32 index)
{
    u32 addr = word(0x780 + ((arg >> 2) & 31u) * 2);
    addr += (arg & 1u) + (arg & 2u ? index & 4095u : 0);
    if (control & 0x8000u) return addr & 65535u;
    u32 length = 8192u << ((word(0x402) >> 7) & 3u);
    return (cursor + addr) & (length - 1u);
}

/* One DSP sample. Register writes and effect outputs use the preceding
 * multiply-accumulate's result, while the next product enters the pipeline. */
static void process(const s32 *input, s32 *returns)
{
    s32 acc = 0, pending = 0, frac = 0, y = 0;
    u32 index = 0;
    for (u32 pc = 0; pc < steps; ++pc) {
        u32 p = 0x800 + pc * 8;
        u32 t = word(p), source = word(p + 2), control = word(p + 4), arg = word(p + 6);
        u32 select = (source >> 6) & 63u, mode = (control >> 4) & 3u;
        s32 out = shift_output(acc, mode);
        s32 prev = temp[(cursor + (t >> 8)) & 127u];
        if (source & 32u) memory[source & 31u] = pending;
        s32 in = select < 32 ? memory[select] : select < 48 ? wrap(input[select - 32] * 16, 0x800000u) : 0;
        s32 scale;
        switch ((source >> 13) & 3u) {
        case 0: scale = frac; break;
        case 1: scale = (s16)word(0x700 + ((arg >> 9) & 63u) * 2) >> 3; break;
        case 2: scale = y >> 11; break;
        default: scale = (y >> 4) & 4095; break;
        }
        s32 bias = control & 2u ? 0 : control & 1u ? acc : prev;
        s32 x = source & 0x8000u ? in : prev;
        s32 product = (s32)(((long long)x * scale) >> 12);
        acc = wrap(product + (control & 4u ? -bias : bias), 0x2000000u);
        if (control & 8u) y = in;
        if (control & 64u) frac = mode == 3 ? out & 4095 : out >> 11;
        if (t & 128u) temp[(cursor + t) & 127u] = out;
        if ((pc & 1u) && (control & 0x6000u)) {
            u32 a = delay_address(control, arg, index);
            if (control & 0x2000u) pending = arg & 0x8000u ? (s16)delay[a] * 256 : decode(delay[a]);
            if (control & 0x4000u) delay[a] = arg & 0x8000u ? (u16)(out >> 8) : encode(out);
        }
        if (control & 128u) index = (u32)(mode == 3 ? out >> 12 : in >> 16);
        if (control & 0x1000u) returns[(control >> 8) & 15u] += out >> 8;
    }
    --cursor;
}

void sat_effects_mix(u32 n, float volume)
{
    float left[16], right[16];
    for (u32 k = 0; k < 16; ++k) {
        u32 route = word(k * 32 + 0x16), level = (route >> 5) & 7u, pan = route & 15u;
        float gain = level ? volume / (float)(128u >> level) : 0.0f;
        float side = pan == 15 ? 0.0f : gain * exp2f(-0.5f * (float)pan);
        left[k] = route & 16u ? gain : side;
        right[k] = route & 16u ? side : gain;
    }
    for (u32 i = 0; i < n; ++i) {
        s32 returns[16] = {0};
        process(bus[i], returns);
        for (u32 k = 0; k < 16; ++k) {
            sat_effects_return[2 * offset] += (s16)returns[k] * left[k];
            sat_effects_return[2 * offset + 1] += (s16)returns[k] * right[k];
        }
        ++offset;
    }
}
