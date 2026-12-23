/* The nativiser's vector_inline pass (tools/xb_nativise_vmx.py): vector helpers the translator leaves word by word, on SSE, beside
 * xv_simd.h's. A translated file's copy includes this. Each helper keeps its scalar body as xv_<name>_s (the answer key), its route
 * switch out of line as xv_<name>_k (XB_VMX_CHECK=1 runs both and counts, XB_VMX_SCALAR=1 the scalar one) and gets an inline xv_<name>
 * that is the SSE version alone. With the pass off gen/ is compiled as the translator wrote it.
 *
 * An xs_ function that returns int answers a mask of the words it leaves to the scalar body, as in xv_simd.h: here words where the
 * proof below does not hold. Guest memory is big endian, a register's words are native, so a load or a store reverses the bytes of
 * each word (what rd32 and wr32 do one word at a time). */
#ifndef XB_NATIVISE_VMX_H
#define XB_NATIVISE_VMX_H
#include "tc_rt.h"
#include "xv_simd.h"

#define XN_SWAP _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)

/* lvx, stvx: the address is a multiple of 16, so its four words share one address window (tc_port_address). One that is not goes to
 * the scalar body */
static __forceinline int xs_ld(u32 *r, u32 ea)
{
    if (ea & 15u) return 15;
    XVS(r, _mm_shuffle_epi8(_mm_load_si128((const __m128i *)(tc_base + tc_port_address(ea))), XN_SWAP));
    return 0;
}
static __forceinline int xs_st(u32 ea, const u32 *v)
{
    if (ea & 15u) return 15;
    _mm_store_si128((__m128i *)(tc_base + tc_port_address(ea)), _mm_shuffle_epi8(XVL(v), XN_SWAP));
    return 0;
}
/* lvlx, lvrx: the whole quadword around ea is read (it is in the page the wanted bytes are in) and moved left, or right, by a row of a
 * 48-byte table; a selector with its top bit set gives the zeros */
__declspec(selectany) extern const __declspec(align(16)) unsigned char xn_slide[48] = {
    128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
    128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128};
static __forceinline void xn_slide_ld(u32 *r, u32 ea, unsigned at)
{
    __m128i q = _mm_load_si128((const __m128i *)(tc_base + tc_port_address(ea & ~15u)));
    XVS(r, _mm_shuffle_epi8(_mm_shuffle_epi8(q, XVL(xn_slide + at)), XN_SWAP));
}
static __forceinline void xs_ldl(u32 *r, u32 ea) { xn_slide_ld(r, ea, 16u + (ea & 15u)); }
static __forceinline void xs_ldr(u32 *r, u32 ea)
{
    if (ea & 15u) xn_slide_ld(r, ea, ea & 15u);
    else XVS(r, _mm_setzero_si128());   /* no byte before ea in its quadword: nothing read, as the scalar loop */
}

/* the thread's vector file (tc_vr): four words as they are */
static __forceinline void xs_ldv(u32 *r, const u32 *slot) { XVS(r, XVL(slot)); }
static __forceinline void xs_stv(u32 *slot, const u32 *v) { XVS(slot, XVL(v)); }

/* vpermwi128, vrlimi128: a word shuffle by the immediate, written as a byte selector (a constant once inlined) */
#define XN_SEL(k) ((int)(0x03020100u + 0x04040404u * ((u32)(k) & 3u)))
static __forceinline void xs_vpermwi(u32 *r, const u32 *pb, int p)
{
    XVS(r, _mm_shuffle_epi8(XVL(pb), _mm_setr_epi32(XN_SEL(p >> 6), XN_SEL(p >> 4), XN_SEL(p >> 2), XN_SEL(p))));
}
static __forceinline void xs_vrlimi(u32 *r, const u32 *pd, const u32 *pb, int m, int z)
{
    __m128i b = _mm_shuffle_epi8(XVL(pb), _mm_setr_epi32(XN_SEL(z), XN_SEL(z + 1), XN_SEL(z + 2), XN_SEL(z + 3)));
    XVS(r, _mm_blendv_epi8(XVL(pd), b, _mm_setr_epi32(m & 8 ? -1 : 0, m & 4 ? -1 : 0, m & 2 ? -1 : 0, m & 1 ? -1 : 0)));
}

/* 2^n as a single, -31 <= n <= 31 */
static __forceinline __m128 xn_pow2(int n) { return _mm_castsi128_ps(_mm_set1_epi32((127 + n) << 23)); }
/* words to floats, times 2^-sh. The scalar body scales the exact double and rounds once; here the word is rounded to 24 bits and then
 * scaled, which is exact (the result is 0 or at least 2^-31), so the one rounding is the same. An unsigned word goes through double,
 * where it is exact, for the same reason */
static __forceinline void xs_vcfsx(u32 *r, const u32 *pb, int sh)
{
    XVS(r, _mm_castps_si128(_mm_mul_ps(_mm_cvtepi32_ps(XVL(pb)), xn_pow2(-(sh & 31)))));
}
static __forceinline __m128 xn_u2f(__m128i w)   /* the two low words */
{
    __m128d big = _mm_and_pd(_mm_castsi128_pd(_mm_cvtepi32_epi64(_mm_srai_epi32(w, 31))), _mm_set1_pd(4294967296.0));
    return _mm_cvtpd_ps(_mm_add_pd(_mm_cvtepi32_pd(w), big));
}
static __forceinline void xs_vcfux(u32 *r, const u32 *pb, int sh)
{
    __m128i b = XVL(pb);
    __m128 x = _mm_movelh_ps(xn_u2f(b), xn_u2f(_mm_unpackhi_epi64(b, b)));
    XVS(r, _mm_castps_si128(_mm_mul_ps(x, xn_pow2(-(sh & 31)))));
}
/* floats times 2^sh to words, toward zero, saturated, a NaN 0. The product is exact, or infinite where the scalar body's double is past
 * the limit too. No single lies between 2^31 - 1 and 2^31, nor between 2^32 - 1 and 2^32, so comparing with the power is the scalar
 * body's compare. cvttps gives 0x80000000 for every value out of range */
static __forceinline void xs_vctsxs(u32 *r, const u32 *pb, int sh)
{
    __m128 f = _mm_castsi128_ps(XVL(pb)), x = _mm_mul_ps(f, xn_pow2(sh & 31));
    __m128i i = _mm_xor_si128(_mm_cvttps_epi32(x), _mm_castps_si128(_mm_cmpge_ps(x, _mm_set1_ps(2147483648.0f))));
    XVS(r, _mm_and_si128(i, _mm_castps_si128(_mm_cmpord_ps(f, f))));
}
static __forceinline void xs_vctuxs(u32 *r, const u32 *pb, int sh)
{
    __m128 two31 = _mm_set1_ps(2147483648.0f), x = _mm_mul_ps(_mm_castsi128_ps(XVL(pb)), xn_pow2(sh & 31)), hi = _mm_cmpge_ps(x, two31);
    __m128i i = _mm_add_epi32(_mm_cvttps_epi32(_mm_sub_ps(x, _mm_and_ps(hi, two31))), _mm_and_si128(_mm_castps_si128(hi), XB32));
    i = _mm_or_si128(i, _mm_castps_si128(_mm_cmpge_ps(x, _mm_set1_ps(4294967296.0f))));
    XVS(r, _mm_and_si128(i, _mm_castps_si128(_mm_cmpgt_ps(x, _mm_setzero_ps()))));
}

/* vrefp, vrsqrtefp: not the host's estimate instructions, whose bits differ. The scalar body's own operations (the double quotient, the
 * double root, one rounding to single, a denormal result flushed), two words at a time. Words that are a NaN, infinite, zero or
 * denormal, and for the root negative, are left to the scalar body */
static __forceinline __m128 xn_recip(__m128 b, int root)   /* the two low words */
{
    __m128d x = _mm_cvtps_pd(b);
    return _mm_cvtpd_ps(_mm_div_pd(_mm_set1_pd(1.0), root ? _mm_sqrt_pd(x) : x));
}
static __forceinline int xn_estimate(u32 *r, const u32 *pb, int root)
{
    __m128i b = XVL(pb), e = _mm_and_si128(b, XFX);
    __m128i bad = _mm_or_si128(_mm_cmpeq_epi32(e, XFX), _mm_cmpeq_epi32(e, _mm_setzero_si128()));
    __m128 f = _mm_castsi128_ps(b);
    if (root) bad = _mm_or_si128(bad, _mm_srai_epi32(b, 31));
    XVS(r, xs_fflush(_mm_castps_si128(_mm_movelh_ps(xn_recip(f, root), xn_recip(_mm_movehl_ps(f, f), root)))));
    return _mm_movemask_ps(_mm_castsi128_ps(bad));
}
static __forceinline int xs_vrefp(u32 *r, const u32 *pb) { return xn_estimate(r, pb, 0); }
static __forceinline int xs_vrsqrtefp(u32 *r, const u32 *pb) { return xn_estimate(r, pb, 1); }

#endif
