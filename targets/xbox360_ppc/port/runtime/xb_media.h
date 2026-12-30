/* Matched xmedia pixel and motion kernels. Vector state uses guest words.
 * Keep loads before stores, including when a predictor aliases the output. */
#ifndef XB_MEDIA_H
#define XB_MEDIA_H
#include "xb_dsp.h"
#include "xb_xdk_blocks.h"
extern __declspec(thread) u32 tc_vr[128][4];

static __forceinline void xb_pixel_row(u32 dst, const u32 *v)
{
    dst &= ~3u;
    wr32(dst, v[(dst >> 2) & 3u]);
    wr32(dst + 4, v[((dst + 4) >> 2) & 3u]);
}

static __forceinline void xb_bidir(u32 dst, u32 a, u32 b, u32 residual, u32 stride, u32 x)
{
    for (u32 i = 0; i < 8; ++i) {
        u32 p[4], q[4], sum[4], off = x * 4 + i * 48;
        xb_dsp_load(p, a + off);
        xb_dsp_load(q, b + off);
        if (i < 5) XVS(tc_vr[11+i], XVL(q));
        xs_vavguh(tc_vr[1+i], p, q);
        xb_dsp_load(tc_vr[16+i], residual + 16*i);
        xs_vaddshs(sum, tc_vr[1+i], tc_vr[16+i]);
        xs_vpkshus(tc_vr[24+i], sum, sum);
    }
    for (u32 i = 0; i < 8; ++i) xb_pixel_row(dst + i*stride, tc_vr[24+i]);
}

static __forceinline void xb_bias(u32 block, u32 n)
{
    XVS(tc_vr[0], _mm_set1_epi16(128));
    if (n != 32 && n != 64) return;
    for (u32 i = 0; i < n/8; ++i) {
        u32 *v = tc_vr[13-i];
        xb_dsp_load(v, block + i*16);
        u32 *out = i + 1 == n/8 ? tc_vr[0] : v;
        xs_vaddshs(out, v, tc_vr[0]);
        xb_dsp_store(block + i*16, out);
    }
}

static __forceinline void xb_residual(u32 coeff, u32 dst, u32 stride, u32 sp)
{
    static const u8 reg[8] = {0, 0, 2, 0, 1, 31, 30, 3};
    static const u8 output[8] = {13, 0, 13, 12, 11, 10, 9, 8};
    u32 packed[8][4];
    for (u32 i = 0; i < 8; ++i) {
        u32 p = dst + i*stride, pred[4], c[4], sum[4];
        for (u32 j = 0; j < 4; ++j)
            pred[j] = ((u32)rd8(p + 2*j) << 16) | rd8(p + 2*j + 1);
        if (reg[i]) XVS(tc_vr[reg[i]], XVL(pred));
        xb_dsp_load(c, coeff + i*16);
        xs_vaddshs(sum, c, pred);
        if (i >= 5) XVS(tc_vr[11-i], XVL(c));
        if (i == 1) XVS(tc_vr[28], XVL(sum));
        if (i == 7) {
            XVS(tc_vr[7], XVL(sum));
            XVS(tc_vr[29], _mm_setzero_si128());
            for (u32 j = 0; j < 16 - (p & 15u); ++j)
                tc_vr[29][j/4] |= (u32)rd8(p + j) << (24 - 8*(j % 4));
        }
        xs_vpkshus(packed[i], sum, sum);
        XVS(tc_vr[output[i]], XVL(packed[i]));
    }
    /* First store may itself overwrite the saved pointer or stride. */
    wr32(dst & ~3u, packed[0][(dst >> 2) & 3u]);
    u32 second = rd32(sp + 28) + 4;
    wr32(second & ~3u, packed[0][(second >> 2) & 3u]);
    stride = rd32(sp + 36);
    dst = rd32(sp + 28);
    for (u32 i = 1; i < 8; ++i) xb_pixel_row(dst + i*stride, packed[i]);
}

/* The third candidate is read even in the two-neighbour case. */
static __forceinline void xb_motion_vector(u32 frame, s32 count)
{
    u32 pred = 0;
    if (count == 1) pred = rd32(frame + 0x60);
    if (count >= 2) {
        __m128i a = _mm_cvtsi32_si128((int)rd32(frame + 0x60));
        __m128i b = _mm_cvtsi32_si128((int)rd32(frame + 0x64));
        __m128i c = _mm_cvtsi32_si128((int)rd32(frame + 0x68));
        __m128i lo = _mm_min_epi16(a, b), hi = _mm_max_epi16(a, b);
        pred = (u32)_mm_cvtsi128_si32(_mm_max_epi16(lo, _mm_min_epi16(c, hi)));
    }
    wr32(frame + 0x50, pred);
}

static __forceinline void xb_check_rows(u32 src, u32 ref, u32 flag)
{
    for (u32 i = 0; i < 9; ++i, src += 16, ref -= 16) {
        int same;
        if (((src | ref) & 15u) == 0) {
            __m128i a = XVL(tc_base + tc_port_address(src));
            __m128i b = XVL(tc_base + tc_port_address(ref));
            same = _mm_movemask_epi8(_mm_cmpeq_epi8(a, b)) == 65535;
        } else {
            same = rd32(src) == rd32(ref) && rd32(src+4) == rd32(ref+4)
                && rd32(src+8) == rd32(ref+8) && rd32(src+12) == rd32(ref+12);
        }
        if (!same) wr32(flag, i);
    }
}

/* Run/level scatter. The final iteration remains in the guest body to
 * materialise all register temporaries for the following call. */
static __forceinline void xb_coefficients(u64 *cursor, u64 *run, u64 *flags, u64 *count,
                                         u32 scale, u32 bias, u32 scan, u32 map, u32 dst)
{
    while ((u32)*count > 1u) {
        u32 word = rd16((u32)*cursor);
        *cursor += 2;
        *run += word & 63u;
        u32 index = rd8((u32)*run + scan);
        ++*run;
        u32 v = (word >> 8) * scale + bias;
        *flags |= rd8(index + map);
        wr16(dst + index*2, (u16)((word & 128u) ? 0u-v : v));
        --*count;
    }
}
#endif
