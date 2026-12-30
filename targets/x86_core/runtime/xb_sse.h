/* SSE1 single-precision arithmetic of translated original-Xbox code, on bit patterns, exact: docs/XBOX_X86_TARGET.md.
   The host's float arithmetic under /fp:strict is IEEE single, round to nearest; what IEEE leaves open the
   processor decides and is written out here: a NaN operand comes back quieted, the first operand's before the
   second's; an invalid operation gives the default NaN with the sign set; min and max return the second operand
   when either is a NaN or both are zero; a conversion that does not fit gives 0x80000000. Wide SSE operations install the guest controls for
   the arithmetic only, with host exceptions masked, then restore host state. */
#ifndef XB_SSE_H
#define XB_SSE_H
#include <math.h>
#include <string.h>
#include <emmintrin.h>

/* Force the operand snapshots and results to stay inside the MXCSR interval. */
typedef volatile __m128d XbMxVector;
typedef volatile u32 XbMxWord;

static inline __m128d xb_pd(const u32 *p)
{
    return _mm_castsi128_pd(_mm_loadu_si128((const __m128i *)p));
}

static inline void xb_putpd(u32 *p, __m128d v)
{
    _mm_storeu_si128((__m128i *)p, _mm_castpd_si128(v));
}

/* Host optimizers may commute packed ADD and MUL, swapping NaN payloads.
   Keep the raised flags but quiet the original destination NaN first. */
static inline void xb_put_arith(u32 *d, __m128d result, u32 lanes)
{
    u32 out[4];
    xb_putpd(out, result);
    for (u32 i = 0; i < 2u * lanes; i += 2u) {
        u32 hi = d[i+1] & 0x7fffffffu;
        if (hi > 0x7ff00000u || (hi == 0x7ff00000u && d[i])) d[i+1] |= 0x80000u;
        else { d[i] = out[i]; d[i+1] = out[i+1]; }
    }
}

static inline u32 xb_mx_begin(const XbCpu *c)
{
    u32 old = _mm_getcsr();
    _mm_setcsr((c->mxcsr & 0xe040u) | 0x1f80u);
    return old;
}

static inline u32 xb_mx_end(XbCpu *c, u32 old)
{
    u32 raised = _mm_getcsr() & 63u;
    _mm_setcsr(old);
    /* An unmasked invalid conversion aborts before any lane reports PE. */
    if ((raised & 1u) && !(c->mxcsr & 128u)) raised &= ~32u;
    c->mxcsr |= raised;
    return raised & ~(c->mxcsr >> 7);
}

static inline u32 xb_compare_pd(__m128d a, __m128d b, u32 signal)
{
    /* LT is signaling. For UCOMISD test unordered with a quiet
       predicate first so a quiet NaN never reaches LT. */
    if (!signal && (_mm_movemask_pd(_mm_cmpunord_sd(a, b)) & 1)) return 69u;
    if (_mm_movemask_pd(_mm_cmplt_sd(a, b)) & 1) return 1u;
    if (_mm_movemask_pd(_mm_cmpeq_sd(a, b)) & 1) return 64u;
    return (_mm_movemask_pd(_mm_cmpunord_sd(a, b)) & 1) ? 69u : 0u;
}

static inline u32 xb_compare_ps(__m128d x, __m128d y, u32 signal)
{
    __m128 a = _mm_castpd_ps(x), b = _mm_castpd_ps(y);
    /* Consume the signaling LT result before the unordered test. */
    if (!signal && (_mm_movemask_ps(_mm_cmpunord_ss(a, b)) & 1)) return 69u;
    if (_mm_movemask_ps(_mm_cmplt_ss(a, b)) & 1) return 1u;
    if (_mm_movemask_ps(_mm_cmpeq_ss(a, b)) & 1) return 64u;
    return (_mm_movemask_ps(_mm_cmpunord_ss(a, b)) & 1) ? 69u : 0u;
}

#define XB_QNAN 0xffc00000u

static inline float xb_f(u32 v) { float f; memcpy(&f, &v, 4); return f; }
static inline u32 xb_u(float f) { u32 v; memcpy(&v, &f, 4); return v; }
static inline u32 xb_isnan(u32 v) { return (u32)((v & 0x7fffffffu) > 0x7f800000u); }

#define XB_BIN(name, expr) \
    static inline u32 name(u32 a, u32 b) \
    { \
        u32 r; \
        if (xb_isnan(a)) return a | 0x00400000u; \
        if (xb_isnan(b)) return b | 0x00400000u; \
        r = xb_u(expr); \
        return xb_isnan(r) ? XB_QNAN : r; \
    }
XB_BIN(xb_addss, xb_f(a) + xb_f(b))
XB_BIN(xb_subss, xb_f(a) - xb_f(b))
XB_BIN(xb_mulss, xb_f(a) * xb_f(b))
XB_BIN(xb_divss, xb_f(a) / xb_f(b))

static inline u32 xb_sqrtss(u32 a)
{
    if (xb_isnan(a)) return a | 0x00400000u;
    if (a > 0x80000000u) return XB_QNAN; /* negative and not -0 */
    return xb_u(sqrtf(xb_f(a)));
}

static inline u32 xb_minss(u32 a, u32 b)
{
    if (xb_isnan(a) || xb_isnan(b)) return b;
    return xb_f(a) < xb_f(b) ? a : b;
}

static inline u32 xb_maxss(u32 a, u32 b)
{
    if (xb_isnan(a) || xb_isnan(b)) return b;
    return xb_f(a) > xb_f(b) ? a : b;
}

/* cmpss and cmpps: predicate 0 eq, 1 lt, 2 le, 3 unordered, and 4..7 their negations; all ones when it holds. */
static inline u32 xb_cmpss(u32 a, u32 b, u32 pred)
{
    u32 un = xb_isnan(a) | xb_isnan(b), r;
    float x = xb_f(a), y = xb_f(b);
    switch (pred & 3u) {
    case 0: r = (u32)(!un && x == y); break;
    case 1: r = (u32)(!un && x < y); break;
    case 2: r = (u32)(!un && x <= y); break;
    default: r = un; break;
    }
    if (pred & 4u) r ^= 1u;
    return r ? 0xffffffffu : 0u;
}

static inline u32 xb_cvtsi2ss(u32 v) { return xb_u((float)(s32)v); }

static inline u32 xb_cvttss2si(u32 a)
{
    float x = xb_f(a);
    if (xb_isnan(a) || x >= 2147483648.0f || x < -2147483648.0f) return 0x80000000u;
    return (u32)(s32)x;
}

/* Round to nearest, ties to even: MXCSR's reset rounding. */
static inline u32 xb_cvtss2si(u32 a)
{
    double d = (double)xb_f(a), t, frac;
    if (xb_isnan(a)) return 0x80000000u;
    t = floor(d);
    frac = d - t;
    if (frac > 0.5 || (frac == 0.5 && fmod(t, 2.0) != 0.0)) t += 1.0;
    if (!(t >= -2147483648.0 && t <= 2147483647.0)) return 0x80000000u;
    return (u32)(s32)t;
}

/* Unmasked VL128 forms, implemented without a host AVX-512 requirement.
   Accumulate both lanes' exceptions before committing either result. */
static inline u32 xb_vcvtqq2pd(XbCpu *c, u32 v[4])
{
    u32 raised = 0, rc = (c->mxcsr >> 13) & 3u;
    for (u32 i = 0; i < 4; i += 2) {
        u64 x = ((u64)v[i+1] << 32) | v[i], sign = x >> 63;
        u64 mag = sign ? 0ull - x : x;
        if (!mag) continue;
        u32 bit = mag >> 32 ? 32u + xb_bsr((u32)(mag >> 32)) : xb_bsr((u32)mag);
        u64 sig;
        if (bit <= 52) sig = mag << (52 - bit);
        else {
            u32 shift = bit - 52;
            u64 half = 1ull << (shift - 1), rem = mag & (2*half - 1);
            sig = mag >> shift;
            if (rem) {
                raised |= 32;
                if ((rc == 0 && (rem > half || (rem == half && (sig & 1))))
                    || (rc == 1 && sign) || (rc == 2 && !sign)) ++sig;
            }
        }
        x = (sign << 63) | (((u64)(bit + 1022) << 52) + sig);
        v[i] = (u32)x;
        v[i+1] = (u32)(x >> 32);
    }
    c->mxcsr |= raised;
    return raised & ~(c->mxcsr >> 7);
}

static inline u32 xb_vcvttps2qq(XbCpu *c, u32 v[4])
{
    u32 raised = 0;
    for (int i = 1; i >= 0; --i) {
        u32 x = v[i], mag = x & 0x7fffffffu, e = mag >> 23;
        u64 r = 0;
        if (mag >= 0x5f000000u) {
            if (x != 0xdf000000u) raised |= 1;
            r = 1ull << 63;
        } else if (e < 127) {
            if (mag && (e || !(c->mxcsr & 64))) raised |= 32;
        } else {
            u64 sig = 0x800000u | (x & 0x7fffffu);
            if (e < 150) {
                r = sig >> (150 - e);
                if ((r << (150 - e)) != sig) raised |= 32;
            } else r = sig << (e - 150);
            if (x >> 31) r = 0ull - r;
        }
        v[i*2] = (u32)r;
        v[i*2+1] = (u32)(r >> 32);
    }
    c->mxcsr |= raised;
    return raised & ~(c->mxcsr >> 7);
}

#endif
