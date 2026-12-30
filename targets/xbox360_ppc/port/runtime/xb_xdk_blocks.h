/* Common XDK callback packs and xmedia integer datapath. */
#ifndef XB_XDK_BLOCKS_H
#define XB_XDK_BLOCKS_H
#include "tc_rt.h"
#include "xv_simd.h"

static __forceinline void xb_stack_args(u64 *out, u32 sp)
{
    u32 p = sp + 80;
    if (!xb_vmx_mode && !(p & 15)) {
        for (u32 i = 0; i < 8; i += 2) {
            __m128i v = XVL(tc_base + tc_port_address(p + i*8));
            XVS(out + i, _mm_shuffle_epi8(v, _mm_setr_epi8(7,6,5,4,3,2,1,0,15,14,13,12,11,10,9,8)));
        }
    } else {
        for (u32 i = 0; i < 8; ++i) out[i] = rd64(p + 8*i);
    }
}

static __forceinline u64 xb_sld(u64 bits, u64 shift) { return shift & 64 ? 0 : bits << (shift & 63); }
static __forceinline u64 xb_srd(u64 bits, u64 shift) { return shift & 64 ? 0 : bits >> (shift & 63); }
static __forceinline u64 xb_slw(u64 bits, u64 shift) { return shift & 32 ? 0 : (u32)bits << (shift & 31); }
static __forceinline u64 xb_mullw(u64 a, u64 b) { return (u64)((s64)(s32)a * (s32)b); }

/* Extract a VLC prefix, preserving the original 64-bit temporaries a refill
 * callback observes. Negative remaining counts still dispatch the guest refill. */
static __forceinline u64 xb_read_bits(u32 addr, u64 count, u64 carry, u64 *bits,
                                      u64 *remaining, u64 *shifted, u64 *value)
{
    *bits = rd64(addr);
    *remaining = (u64)rd32(addr+8) - count;
    wr32(addr+8, (u32)*remaining);
    *shifted = xb_sld(*bits, count);
    *value = xb_srd(*bits, 64-count);
    wr64(addr, *shifted);
    return (u32)*value + carry;
}

/* Two mullw then a biased arithmetic shift. Only the low product word
 * survives. Capture all five inputs before scattering the results. */
static __forceinline void xb_scale_five(u32 src, u32 dst, u32 factor,
                                        u64 *a, u64 *b, u64 *c, u64 *d)
{
    u32 v[4];
    for (u32 i = 0; i < 4; ++i) v[i] = (u32)(s16)rd16(src + 2*i - 2);
    if (!xb_vmx_mode) {
        __m128i p = _mm_mullo_epi32(XVL(v), _mm_set1_epi32((int)factor));
        XVS(v, _mm_srai_epi32(_mm_add_epi32(p, _mm_set1_epi32(0x20000)), 18));
    } else {
        for (u32 i = 0; i < 4; ++i) v[i] = (u32)((s32)(v[i]*factor + 0x20000u) >> 18);
    }
    *a = (u64)(s32)v[0];
    *b = (u64)(s32)v[1];
    *c = (u64)(s32)v[2];
    *d = (u64)(s32)v[3];
    wr16(dst-2, (u16)((s32)((u32)(s16)rd16(src-4)*factor + 0x20000u) >> 18));
}
#endif
