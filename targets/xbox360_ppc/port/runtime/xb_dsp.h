/* XAudio1 block kernels, included only on an exact match. */
#ifndef XB_DSP_H
#define XB_DSP_H
#include "tc_rt.h"
#include "xb_xdk_blocks.h"

/* lvsl-style left load followed by vsldoi 2 consumes its first two
 * bytes. At offset 15 the second byte comes from the zero fill. */
static __forceinline u32 xb_src_sample(u32 p)
{
    return (p & 15u) == 15u ? (u32)rd8(p) << 8 : (u32)rd16(p);
}

/* Eight shifts replace every halfword of each vector. Keep the 32.32
 * phase including wrapping and the address of the last sample. */
static __forceinline u64 xb_src_block(u64 base, u64 *phase, u64 step, int stereo,
                                     u32 *left, u32 *next_left, u32 *right, u32 *next_right)
{
    u64 cursor = *phase, last = 0;
    for (unsigned j = 0; j < 4; ++j) {
        u32 l = 0, nl = 0, r = 0, nr = 0;
        for (int k = 0; k < 2; ++k) {
            last = base + ((u32)(cursor >> 32) << (stereo ? 2 : 1));
            cursor += step;
            u32 p = (u32)last;
            l = (l << 16) | xb_src_sample(p);
            if (stereo) {
                r = (r << 16) | xb_src_sample(p + 2u);
                nr = (nr << 16) | xb_src_sample(p + 6u);
                nl = (nl << 16) | xb_src_sample(p + 4u);
            } else {
                nl = (nl << 16) | xb_src_sample(p + 2u);
            }
        }
        left[j] = l;
        next_left[j] = nl;
        if (stereo) {
            right[j] = r;
            next_right[j] = nr;
        }
    }
    *phase = cursor;
    return last;
}

static __forceinline __m128i xb_dsp_swap(__m128i v)
{
    return _mm_shuffle_epi8(v, _mm_setr_epi8(3,2,1,0,7,6,5,4,11,10,9,8,15,14,13,12));
}

static __forceinline void xb_dsp_load(u32 *v, u32 addr)
{
    XVS(v, xb_dsp_swap(_mm_loadu_si128((const __m128i *)(tc_base + tc_port_address(addr & ~15u)))));
}

static __forceinline void xb_dsp_store(u32 addr, const u32 *v)
{
    _mm_storeu_si128((__m128i *)(tc_base + tc_port_address(addr & ~15u)), xb_dsp_swap(XVL(v)));
}

/* Return the completed prefix. Never commit a lane needing the scalar VMX
 * rules. Leave at least the last iteration to the translator to materialise
 * all live temporary registers. Scratch writes precede output even on alias. */
static __forceinline u32 xb_router_prefix(u32 src, u32 dst, u32 scratch, u32 *gain,
                                         const u32 *step, int accumulate)
{
    if (xb_vmx_mode || (accumulate && !xs_fma_ok())) return 0;
    u32 i;
    for (i = 0; i < 63; ++i) {
        u32 in[4], old[4], next[4], out[4];
        xb_dsp_load(in, src);
        if (xs_vaddfp(next, gain, step)) break;
        if (accumulate) {
            xb_dsp_load(old, dst);
            if (xs_fma4(out, in, gain, old, 0)) break;
        } else if (xs_vmulfp(out, in, gain)) break;
        XVS(gain, XVL(next));
        xb_dsp_store(scratch, next);
        xb_dsp_store(dst, out);
        src += 16;
        dst += 16;
    }
    return i;
}

/* Q15 samples and Q31 fractions. The right shift makes all fractions
 * signed-convertible. Scaling by powers of two is exact. */
static __forceinline void xb_src_q15(u32 *v)
{
    __m128 f = _mm_mul_ps(_mm_cvtepi32_ps(XVL(v)), _mm_set1_ps(1.0f/32768.0f));
    XVS(v, _mm_castps_si128(f));
}

static __forceinline int xb_src_interp(u32 *out, const u32 *a, const u32 *b,
                                        const u32 *phase, const u32 *gain, int high)
{
    u32 start[4], end[4], delta[4], scaled[4], weight[4], fraction[4];
    if (high) {
        xs_vupkhsh(start, a);
        xs_vupkhsh(end, b);
    } else {
        xs_vupklsh(start, a);
        xs_vupklsh(end, b);
    }
    xb_src_q15(start);
    xb_src_q15(end);
    __m128 f = _mm_cvtepi32_ps(_mm_srli_epi32(XVL(phase), 1));
    XVS(fraction, _mm_castps_si128(_mm_mul_ps(f, _mm_set1_ps(1.0f/2147483648.0f))));
    return xs_vmulfp(scaled, start, gain) || xs_vsubfp(delta, end, start)
        || xs_vmulfp(weight, fraction, gain) || xs_fma4(out, delta, weight, scaled, 0);
}

static __forceinline void xb_src_prefix(u64 *base, u64 *phase, u64 step, u64 *dst, u64 *remaining,
                                        u64 *previous, int stereo, u32 *lo, u32 *hi, const u32 *advance,
                                        u32 *first, u32 *last, const u32 *ramp)
{
    if (xb_vmx_mode || !xs_fma_ok()) return;
    while ((s32)*remaining > 8) {
        u32 l[4], nl[4], r[4], nr[4], out[4][4], next[2][4];
        u64 pos = *phase;
        xb_src_block(*base, &pos, step, stereo, l, nl, r, nr);
        if (xb_src_interp(out[0], l, nl, lo, first, 1) || xb_src_interp(out[1], l, nl, hi, last, 0)
            || (stereo && (xb_src_interp(out[2], r, nr, lo, first, 1)
                           || xb_src_interp(out[3], r, nr, hi, last, 0)))
            || xs_vaddfp(next[0], first, ramp) || xs_vaddfp(next[1], last, ramp)) return;
        if (stereo) {
            xb_dsp_store((u32)*dst + 1024, out[2]);
            xb_dsp_store((u32)*dst + 1040, out[3]);
            xb_dsp_store((u32)*dst, out[0]);
            xb_dsp_store((u32)*dst + 16, out[1]);
        } else {
            xb_dsp_store((u32)*dst + 16, out[1]);
            xb_dsp_store((u32)*dst, out[0]);
        }
        XVS(first, XVL(next[0]));
        XVS(last, XVL(next[1]));
        XVS(lo, _mm_add_epi32(XVL(lo), XVL(advance)));
        XVS(hi, _mm_add_epi32(XVL(hi), XVL(advance)));
        *base += (u32)(pos >> 32) << (stereo ? 2 : 1);
        *previous = *base;
        *phase = (u32)pos;
        *remaining -= 8;
        *dst += 32;
    }
}


/* Consume complete four-vector groups. All inputs precede all stores so
 * overlapping and aliased mappings retain the guest's iteration order. */
static __forceinline u32 xb_mix_prefix(u32 dst, u32 src, const u32 *step,
                                       u32 *a, u32 *b, u32 *c, u32 *d)
{
    u32 *g[] = {a, b, c, d};
    if (xb_vmx_mode || !xs_fma_ok()) return 0;
    for (u32 i = 0; i < 15; ++i) {
        u32 out[4][4], next[4][4];
        for (u32 j = 0; j < 4; ++j) {
            u32 x[4], y[4];
            xb_dsp_load(x, src + 16*j);
            xb_dsp_load(y, dst + 16*j);
            if (xs_fma4(out[j], x, g[j], y, 0) || xs_vaddfp(next[j], g[j], step)) return i;
        }
        for (u32 j = 0; j < 4; ++j) XVS(g[j], XVL(next[j]));
        xb_dsp_store(dst + 48, out[3]);
        for (u32 j = 0; j < 3; ++j) xb_dsp_store(dst + 16*j, out[j]);
        dst += 64;
        src += 64;
    }
    return 15;
}

/* Princeton stereo room output stage. Each row supplies four direct
 * products and four wet/dry pairs. Leave the final row for vector exports. */
static __forceinline u32 xb_room_prefix(const u32 *inputs, const u32 *outputs,
                                        const u32 *direct, const u32 *wet, const u32 *dry)
{
    if (xb_vmx_mode || !xs_fma_ok()) return 0;
    for (u32 i = 0; i < 31; ++i) {
        u32 out[8][4];
        for (u32 j = 0; j < 4; ++j) {
            u32 x[4], y[4], z[4], tmp[4];
            xb_dsp_load(x, inputs[j] + 32*i);
            xb_dsp_load(y, inputs[j+4] + 32*i);
            xb_dsp_load(z, inputs[j+8] + 32*i);
            if (xs_vmulfp(out[j], direct, x) || xs_vmulfp(tmp, dry, z)
                || xs_fma4(out[j+4], wet, y, tmp, 0)) return i;
        }
        for (u32 j = 0; j < 8; ++j) xb_dsp_store(outputs[j] + 32*i, out[j]);
    }
    return 31;
}

/* XMA per-voice channel histories. Keep the last channel in the source
 * body for f13, r6 and r10. Reload both descriptor fields after each row. */
static __forceinline u32 xb_xma_reset(u32 voice, f64 initial)
{
    u32 i = 0;
    while (i + 1 < rd8(voice + 0x34)) {
        u32 p = rd32(voice + 0xb8) + 0x58*i;
        u32 gain = rd32(voice + 0x6c);
        if ((gain & 0x7f800000u) == 0x7f800000u || (p & 7u)) break;
        u32 x = tc_port_address(p), y = tc_port_address(voice);
        if ((p & 0x1fffffffu) > 0x1fffffb4u || (voice & 0x1fffffffu) > 0x1fffff44u ||
            (x <= y + 0xbbu && x + 0x4bu >= y)) break;
        wr32(p + 0x28, gain);
        wr32(p + 0x24, gain);
        for (u32 k = 0; k < 6; ++k) wr32(p + 0x34 + k*4, 0);
        wrf32d(p + 0x30, initial);
        ++i;
    }
    return i;
}

/* Float LinearVector. Aligned left loads contribute only word zero.
 * Keep the last channel on the scalar path for v12 and v13. */
static __forceinline u32 xb_float_channels(u32 left, u32 right, u32 dst,
                                           u32 count, const u32 *weights)
{
    if (xb_vmx_mode || ((left | right) & 3u) || !count) return 0;
    u32 i;
    for (i = 0; i < count-1; ++i) {
        u32 l = rd32(left + 4*i);
        u32 samples[] = {rd32(right + 4*i), l, l, l}, out[4];
        if (xs_vmsum3fp(out, samples, weights)) break;
        wr32((dst + 1024*i) & ~3u, out[0]);
    }
    return i;
}

/* Reverb tap accumulation. Only narrow exact finite single operands.
 * Use the original helper for exceptional values or another FP contract. */
static inline f64 xb_room_madd(f64 x, f64 y, f64 z)
{
#if TC_FMA_FUSED && TC_FMA_FAST
    if (!xb_vmx_mode && !(_mm_getcsr() & 0xe040u) && xs_fma_ok() && (f64)(f32)x == x && (f64)(f32)y == y && (f64)(f32)z == z
        && x-x == 0.0 && y-y == 0.0 && z-z == 0.0) {
        __m128 r = _mm_fmadd_ss(_mm_set_ss((f32)x), _mm_set_ss((f32)y), _mm_set_ss((f32)z));
        return (f64)_mm_cvtss_f32(r);
    }
#endif
    return ppc_fmadds(x, y, z);
}

#endif
