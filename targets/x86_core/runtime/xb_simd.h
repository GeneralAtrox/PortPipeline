/* Win32 extended floating-point instructions. Keep the ISA requirement local
 * to the corresponding guest instruction, even in a default-ISA build.
 * Include before xb_sse.h in a generated body or after it in a test. */
#ifndef XB_SIMD_H
#define XB_SIMD_H
#include "xb_sse.h"
#include <smmintrin.h>

#ifdef __clang__
#define XB_ISA(x) __attribute__((target(x)))
#else
#define XB_ISA(x)
#endif

#define XB_FP_BEGIN(tag, isa) \
    static inline XB_ISA(isa) u32 xb_##tag(u32 *d, const u32 *s, u32 imm, XbCpu *c) { \
        u32 saved = xb_mx_begin(c); \
        volatile __m128d a = xb_pd(d), b = xb_pd(s), v; \
        (void)imm;
#define XB_FP_END \
        if (xb_mx_end(c, saved)) return 1; \
        xb_putpd(d, v); \
        return 0; \
    }

#define XB_PS(x) _mm_castpd_ps(x)
#define XB_PD(x) _mm_castps_pd(x)
#define XB_PD_OP(op) XB_FP_BEGIN(op##pd, "sse3") v = _mm_##op##_pd(a, b); XB_FP_END
#define XB_PS_OP(op) XB_FP_BEGIN(op##ps, "sse3") v = XB_PD(_mm_##op##_ps(XB_PS(a), XB_PS(b))); XB_FP_END
XB_PD_OP(hadd)
XB_PD_OP(hsub)
XB_PS_OP(hsub)
XB_PD_OP(addsub)
XB_PS_OP(addsub)

/* Intrinsic controls are immediate-only. Select the input products here
 * and apply the output mask after capturing exceptions from all products. */
#define XB_DP_PS(i) case i: v = XB_PD(_mm_dp_ps(XB_PS(a), XB_PS(b), (i)*16+15)); break;
#define XB_DP_PD(i) case i: v = _mm_dp_pd(a, b, (i)*16+3); break;
#define XB_FOUR(f, k) f(k) f(k+1) f(k+2) f(k+3)
#define XB_ALL(f) XB_FOUR(f, 0) XB_FOUR(f, 4) XB_FOUR(f, 8) XB_FOUR(f, 12)

XB_FP_BEGIN(dpps, "sse4.1")
    switch (imm >> 4) { XB_ALL(XB_DP_PS) default: return xb_mx_end(c, saved); }
    if (xb_mx_end(c, saved)) return 1;
    xb_putpd(d, v);
    for (u32 i = 0; i < 4; ++i) if (!(imm & (1u << i))) d[i] = 0;
    return 0;
}
XB_FP_BEGIN(dppd, "sse4.1")
    switch ((imm >> 4) & 3u) { XB_FOUR(XB_DP_PD, 0) default: return xb_mx_end(c, saved); }
    if (xb_mx_end(c, saved)) return 1;
    xb_putpd(d, v);
    if (!(imm & 1u)) d[0] = d[1] = 0;
    if (!(imm & 2u)) d[2] = d[3] = 0;
    return 0;
}

#define XB_RPS(i) case i: v = XB_PD(_mm_round_ps(XB_PS(b), i)); break;
#define XB_RPD(i) case i: v = _mm_round_pd(b, i); break;
#define XB_RSS(i) case i: v = XB_PD(_mm_round_ss(XB_PS(a), XB_PS(b), i)); break;
#define XB_RSD(i) case i: v = _mm_round_sd(a, b, i); break;
#define XB_ROUND(tag, op) XB_FP_BEGIN(tag, "sse4.1") \
    (void)a; \
    switch (imm & 15u) { XB_ALL(op) default: return xb_mx_end(c, saved); } \
    XB_FP_END
XB_ROUND(roundps, XB_RPS)
XB_ROUND(roundpd, XB_RPD)
XB_ROUND(roundss, XB_RSS)
XB_ROUND(roundsd, XB_RSD)

#undef XB_ROUND
#undef XB_RSD
#undef XB_RSS
#undef XB_RPD
#undef XB_RPS
#undef XB_DP_PS
#undef XB_DP_PD
#undef XB_ALL
#undef XB_FOUR
#undef XB_PS_OP
#undef XB_PD_OP
#undef XB_PS
#undef XB_PD
#undef XB_FP_BEGIN
#undef XB_FP_END
#undef XB_ISA
#endif
