/* x64 port helpers. The judge still emits the original scalar definitions.
 * The self-comparison is unordered only for NaNs. Both Windows compilers
 * implement ucomineq with unordered semantics under /fp:strict. */
#ifndef TC_PPC_SIMD_H
#define TC_PPC_SIMD_H
#include <emmintrin.h>
#if defined(GC_PPC_FMA) && defined(__AVX2__)
#include <immintrin.h>
#endif

typedef __m128d PpcPair;
TC_PPC_API PpcPair ppc_pair(f64 x, f64 y) { return _mm_set_pd(y, x); }
TC_PPC_API f64 ppc_lo(PpcPair x) { return _mm_cvtsd_f64(x); }
TC_PPC_API f64 ppc_hi(PpcPair x) { return ppc_lo(_mm_unpackhi_pd(x, x)); }

TC_PPC_API f64 ppc_px_lfs(f32 f)
{
    /* CVTSS2SD already widens sign and payload. Undo its quieting bit
     * only for signalling NaNs (magnitude strictly between inf and qNaN). */
    u32 bits;
    memcpy(&bits, &f, sizeof bits);
    u32 snan = ((bits & 0x7fffffffu) - 0x7f800001u) < 0x003fffffu;
    if (snan) return bitsd(tc_ppc_dbits((f64)f) ^ (1ull << 51));
    return (f64)f;
}

TC_PPC_API f64 ppc_binary_result(PpcPair r, f64 a, f64 b)
{
#ifdef _MSC_VER
    if (_mm_ucomineq_sd(r, r)) return fused_nan(a, b, 0.0);
#else
    if (_mm_movemask_pd(_mm_cmpunord_sd(r, r)) & 1) return fused_nan(a, b, 0.0);
#endif
    return ppc_lo(r);
}

#define PPC_BINARY(name, op) \
    TC_PPC_API f64 ppc_px_f##name(f64 a, f64 b) \
    { return ppc_binary_result(op(_mm_set_sd(a), _mm_set_sd(b)), a, b); }
PPC_BINARY(add, _mm_add_sd)
PPC_BINARY(sub, _mm_sub_sd)
PPC_BINARY(mul, _mm_mul_sd)
PPC_BINARY(div, _mm_div_sd)
#undef PPC_BINARY

TC_PPC_API PpcPair ppc_ps_round(PpcPair r)
{
    return _mm_cvtps_pd(_mm_cvtpd_ps(r));
}

#define PPC_PS_BINARY(name, op) \
    TC_PPC_API PpcPair ppc_ps_##name(PpcPair a, PpcPair b) \
    { \
        PpcPair r = op(a, b); \
        if (_mm_movemask_pd(_mm_cmpunord_pd(r, r))) \
            r = ppc_pair(ppc_px_f##name(ppc_lo(a), ppc_lo(b)), ppc_px_f##name(ppc_hi(a), ppc_hi(b))); \
        return ppc_ps_round(r); \
    }
PPC_PS_BINARY(add, _mm_add_pd)
PPC_PS_BINARY(sub, _mm_sub_pd)
PPC_PS_BINARY(mul, _mm_mul_pd)
PPC_PS_BINARY(div, _mm_div_pd)
#undef PPC_PS_BINARY

TC_PPC_API PpcPair ppc_ps_muls0(PpcPair a, PpcPair c) { return ppc_ps_mul(a, _mm_unpacklo_pd(c, c)); }
TC_PPC_API PpcPair ppc_ps_muls1(PpcPair a, PpcPair c) { return ppc_ps_mul(a, _mm_unpackhi_pd(c, c)); }

#if defined(GC_PPC_FMA) && defined(__AVX2__)
/* Opt-in only on an FMA3 build target. A product of finite widened
 * singles is exact in binary64, including the smallest subnormals. */
TC_PPC_API int ppc_widened(f64 x) { return (f64)(f32)x == x && x - x == 0.0; }
#endif

TC_PPC_API PpcPair ppc_ps_mac(PpcPair a, PpcPair c, PpcPair b, int sub, int neg)
{
    PpcPair r;
#if defined(GC_PPC_FMA) && defined(__AVX2__)
    if (ppc_widened(ppc_lo(a)) && ppc_widened(ppc_hi(a)) && ppc_widened(ppc_lo(c)) && ppc_widened(ppc_hi(c)))
        r = sub ? _mm_fmsub_pd(a, c, b) : _mm_fmadd_pd(a, c, b);
    else
#endif
    {
        PpcPair p = _mm_mul_pd(a, c);
        r = sub ? _mm_sub_pd(p, b) : _mm_add_pd(p, b);
    }
    if (_mm_movemask_pd(_mm_cmpunord_pd(r, r))) {
        /* Order is A, B, C even though assembly lists A, C, B.
         * Negative forms must preserve the NaN's sign. */
        f64 x = sub ? ppc_fmsubs(ppc_lo(a), ppc_lo(c), ppc_lo(b)) : ppc_fmadds(ppc_lo(a), ppc_lo(c), ppc_lo(b));
        f64 y = sub ? ppc_fmsubs(ppc_hi(a), ppc_hi(c), ppc_hi(b)) : ppc_fmadds(ppc_hi(a), ppc_hi(c), ppc_hi(b));
        return ppc_pair(neg && x == x ? -x : x, neg && y == y ? -y : y);
    }
    r = ppc_ps_round(r);
    return neg ? _mm_xor_pd(r, _mm_set1_pd(-0.0)) : r;
}

TC_PPC_API PpcPair ppc_ps_madd(PpcPair a, PpcPair c, PpcPair b)  { return ppc_ps_mac(a, c, b, 0, 0); }
TC_PPC_API PpcPair ppc_ps_msub(PpcPair a, PpcPair c, PpcPair b)  { return ppc_ps_mac(a, c, b, 1, 0); }
TC_PPC_API PpcPair ppc_ps_nmadd(PpcPair a, PpcPair c, PpcPair b) { return ppc_ps_mac(a, c, b, 0, 1); }
TC_PPC_API PpcPair ppc_ps_nmsub(PpcPair a, PpcPair c, PpcPair b) { return ppc_ps_mac(a, c, b, 1, 1); }
TC_PPC_API PpcPair ppc_ps_madds0(PpcPair a, PpcPair c, PpcPair b) { return ppc_ps_madd(a, _mm_unpacklo_pd(c, c), b); }
TC_PPC_API PpcPair ppc_ps_madds1(PpcPair a, PpcPair c, PpcPair b) { return ppc_ps_madd(a, _mm_unpackhi_pd(c, c), b); }

/* The other lane is copied verbatim, even if it holds a signalling NaN. */
TC_PPC_API PpcPair ppc_ps_sum0(PpcPair a, PpcPair c, PpcPair b)
{
    return _mm_move_sd(c, _mm_set_sd(ppc_frsp(ppc_px_fadd(ppc_lo(a), ppc_hi(b)))));
}
TC_PPC_API PpcPair ppc_ps_sum1(PpcPair a, PpcPair c, PpcPair b)
{
    return _mm_unpacklo_pd(c, _mm_set_sd(ppc_frsp(ppc_px_fadd(ppc_lo(a), ppc_hi(b)))));
}
TC_PPC_API PpcPair ppc_ps_sel(PpcPair a, PpcPair c, PpcPair b)
{
    PpcPair mask = _mm_cmpge_pd(a, _mm_setzero_pd());
    return _mm_or_pd(_mm_and_pd(mask, c), _mm_andnot_pd(mask, b));
}
TC_PPC_API PpcPair ppc_ps_merge00(PpcPair a, PpcPair b) { return _mm_unpacklo_pd(a, b); }
TC_PPC_API PpcPair ppc_ps_merge01(PpcPair a, PpcPair b) { return _mm_shuffle_pd(a, b, 2); }
TC_PPC_API PpcPair ppc_ps_merge10(PpcPair a, PpcPair b) { return _mm_shuffle_pd(a, b, 1); }
TC_PPC_API PpcPair ppc_ps_merge11(PpcPair a, PpcPair b) { return _mm_unpackhi_pd(a, b); }
TC_PPC_API PpcPair ppc_ps_mr(PpcPair b) { return b; }
TC_PPC_API PpcPair ppc_ps_neg(PpcPair b) { return _mm_xor_pd(_mm_set1_pd(-0.0), b); }
TC_PPC_API PpcPair ppc_ps_abs(PpcPair b) { return _mm_andnot_pd(_mm_set1_pd(-0.0), b); }
TC_PPC_API PpcPair ppc_ps_nabs(PpcPair b) { return _mm_or_pd(_mm_set1_pd(-0.0), b); }
#endif
