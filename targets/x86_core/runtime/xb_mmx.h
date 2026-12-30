/* MMX and the Pentium III's integer SIMD additions of translated original-Xbox code, exact: docs/XBOX_X86_TARGET.md,
   "MMX and SSE1". An mm register is the low 64 bits of the x87 physical register of the same number (c->st[n].sig),
   as on the processor: every MMX instruction but emms sets TOP to 0 and every tag valid (XB_MMX), a write to mm n
   also sets that register's sign and exponent bits to all ones (XB_MMW), and emms empties every tag. The packed
   operations below work on the 64 bits as lanes of 8, 16 or 32 bits, lowest lane first. Written from the Intel
   instruction reference; our own code. */
#ifndef XB_MMX_H
#define XB_MMX_H
#include "xb_sse.h"

#define XB_MMX(c) ((c)->ftop = 0u, (c)->fempty = 0u)
#define XB_MMW(c, n, v) ((c)->st[n].sig = (v), (c)->st[n].se = 0xffffu)

static inline u64 xb_lmask(u32 w) { return w == 64u ? ~0ull : (1ull << w) - 1u; }
static inline s64 xb_lsx(u64 x, u32 w) { return w == 64u ? (s64)x : (s64)(x << (64u - w)) >> (64u - w); }
static inline s64 xb_clamp(s64 v, s64 lo, s64 hi) { return v < lo ? lo : v > hi ? hi : v; }

enum { XB_PADD, XB_PSUB, XB_PADDS, XB_PSUBS, XB_PADDUS, XB_PSUBUS, XB_PCMPEQ, XB_PCMPGT, XB_PMULL, XB_PMULH,
       XB_PMULHU, XB_PAVG, XB_PMINU, XB_PMAXU, XB_PMINS, XB_PMAXS };

#if defined(_M_X64) || defined(_M_IX86) || defined(__SSE2__)
#include <emmintrin.h>
#define XB_SIMD 1
static inline __m128i xb_m64(u64 v) { return _mm_loadl_epi64((const __m128i *)&v); }
static inline u64 xb_lo(__m128i v)
{
    u64 bits;
    _mm_storel_epi64((__m128i *)&bits, v);
    return bits;
}
#endif

/* One lane-wise operation of lane width w on a and b. */
static inline u64 xb_pop(u32 op, u32 w, u64 a, u64 b)
{
#ifdef XB_SIMD
    __m128i x0 = xb_m64(a), y0 = xb_m64(b);
#define XB_LANES(fn) xb_lo(w == 8 ? _mm_##fn##8(x0, y0) : w == 16 ? _mm_##fn##16(x0, y0) : _mm_##fn##32(x0, y0))
#define XB_SHORT(fn) xb_lo(w == 8 ? _mm_##fn##8(x0, y0) : _mm_##fn##16(x0, y0))
    switch (op) {
    case XB_PADD: return XB_LANES(add_epi);
    case XB_PSUB: return XB_LANES(sub_epi);
    case XB_PCMPEQ: return XB_LANES(cmpeq_epi);
    case XB_PCMPGT: return XB_LANES(cmpgt_epi);
    case XB_PADDS: return XB_SHORT(adds_epi);
    case XB_PSUBS: return XB_SHORT(subs_epi);
    case XB_PADDUS: return XB_SHORT(adds_epu);
    case XB_PSUBUS: return XB_SHORT(subs_epu);
    case XB_PAVG: return XB_SHORT(avg_epu);
    case XB_PMULL: return xb_lo(_mm_mullo_epi16(x0, y0));
    case XB_PMULH: return xb_lo(_mm_mulhi_epi16(x0, y0));
    case XB_PMULHU: return xb_lo(_mm_mulhi_epu16(x0, y0));
    case XB_PMINU: return xb_lo(_mm_min_epu8(x0, y0));
    case XB_PMAXU: return xb_lo(_mm_max_epu8(x0, y0));
    case XB_PMINS: return xb_lo(_mm_min_epi16(x0, y0));
    case XB_PMAXS: if (w == 16) return xb_lo(_mm_max_epi16(x0, y0)); break;
    }
#undef XB_SHORT
#undef XB_LANES
#endif
    u64 m = xb_lmask(w), r = 0;
    s64 smin = -(s64)(1ull << (w - 1u)), smax = (s64)(1ull << (w - 1u)) - 1;
    u32 i;
    for (i = 0; i < 64u; i += w) {
        u64 x = (a >> i) & m, y = (b >> i) & m, v;
        s64 sx = xb_lsx(x, w), sy = xb_lsx(y, w);
        switch (op) {
        case XB_PADD: v = x + y; break;
        case XB_PSUB: v = x - y; break;
        case XB_PADDS: v = (u64)xb_clamp(sx + sy, smin, smax); break;
        case XB_PSUBS: v = (u64)xb_clamp(sx - sy, smin, smax); break;
        case XB_PADDUS: v = x + y > m ? m : x + y; break;
        case XB_PSUBUS: v = x > y ? x - y : 0u; break;
        case XB_PCMPEQ: v = x == y ? m : 0u; break;
        case XB_PCMPGT: v = sx > sy ? m : 0u; break;
        case XB_PMULL: v = (u64)(sx * sy); break;
        case XB_PMULH: v = (u64)((sx * sy) >> w); break;
        case XB_PMULHU: v = (x * y) >> w; break;
        case XB_PAVG: v = (x + y + 1u) >> 1; break;
        case XB_PMINU: v = x < y ? x : y; break;
        case XB_PMAXU: v = x > y ? x : y; break;
        case XB_PMINS: v = sx < sy ? x : y; break;
        default: v = sx > sy ? x : y; break;
        }
        r |= (v & m) << i;
    }
    return r;
}

/* Shifts of every lane of width w by a 64-bit count n: kind 0 logical right, 1 arithmetic right, 2 left. A count past
   the lane width clears the lane (right arithmetic: fills it with the sign). */
static inline u64 xb_psh(u32 kind, u32 w, u64 a, u64 n)
{
#ifdef XB_SIMD
    __m128i val = xb_m64(a), count = xb_m64(n);
    if (kind == 1u) return xb_lo(w == 16 ? _mm_sra_epi16(val, count) : _mm_sra_epi32(val, count));
    if (!kind) return xb_lo(w == 16 ? _mm_srl_epi16(val, count) :
                            w == 32 ? _mm_srl_epi32(val, count) : _mm_srl_epi64(val, count));
    return xb_lo(w == 16 ? _mm_sll_epi16(val, count) :
                 w == 32 ? _mm_sll_epi32(val, count) : _mm_sll_epi64(val, count));
#else
    u64 m = xb_lmask(w), r = 0;
    u32 i, k = n >= w ? w : (u32)n;
    for (i = 0; i < 64u; i += w) {
        u64 x = (a >> i) & m, v;
        if (kind == 1u) v = (u64)(xb_lsx(x, w) >> (k == w ? w - 1u : k));
        else if (k == w) v = 0u;
        else v = kind == 0u ? x >> k : x << k;
        r |= (v & m) << i;
    }
    return r;
#endif
}

/* packsswb (w 16), packssdw (w 32): the signed lanes of a then b, saturated to half width; packuswb: unsigned. */
static inline u64 xb_pack(u32 w, u32 uns, u64 a, u64 b)
{
#ifdef XB_SIMD
    __m128i ab = _mm_unpacklo_epi64(xb_m64(a), xb_m64(b));
    return xb_lo(uns ? _mm_packus_epi16(ab, ab) : w == 16 ? _mm_packs_epi16(ab, ab) : _mm_packs_epi32(ab, ab));
#else
    u32 h = w / 2u, i, n = 64u / w;
    s64 lo = uns ? 0 : -(s64)(1ull << (h - 1u)), hi = uns ? (s64)xb_lmask(h) : (s64)(1ull << (h - 1u)) - 1;
    u64 r = 0;
    for (i = 0; i < 2u * n; i++) {
        u64 src = i < n ? a : b;
        s64 v = xb_clamp(xb_lsx((src >> (w * (i % n))) & xb_lmask(w), w), lo, hi);
        r |= ((u64)v & xb_lmask(h)) << (h * i);
    }
    return r;
#endif
}

/* punpckl (hi 0) and punpckh (hi 1): lanes of width w from the low or high halves of a and b, interleaved. */
static inline u64 xb_punpck(u32 w, u32 hi, u64 a, u64 b)
{
#ifdef XB_SIMD
    __m128i x = xb_m64(hi ? a >> 32 : a), y = xb_m64(hi ? b >> 32 : b);
    return xb_lo(w == 8 ? _mm_unpacklo_epi8(x, y) : w == 16 ? _mm_unpacklo_epi16(x, y) : _mm_unpacklo_epi32(x, y));
#else
    u32 i, base = hi ? 32u : 0u;
    u64 r = 0, m = xb_lmask(w);
    for (i = 0; i < 32u / w; i++) {
        r |= ((a >> (base + w * i)) & m) << (2u * w * i);
        r |= ((b >> (base + w * i)) & m) << (2u * w * i + w);
    }
    return r;
#endif
}

static inline u64 xb_pmaddwd(u64 a, u64 b)
{
#ifdef XB_SIMD
    return xb_lo(_mm_madd_epi16(xb_m64(a), xb_m64(b)));
#else
    u32 k;
    u64 r = 0;
    for (k = 0; k < 2u; k++) {
        s64 lo = xb_lsx((a >> (32u * k)) & 0xffffu, 16u) * xb_lsx((b >> (32u * k)) & 0xffffu, 16u);
        s64 hi = xb_lsx((a >> (32u * k + 16u)) & 0xffffu, 16u) * xb_lsx((b >> (32u * k + 16u)) & 0xffffu, 16u);
        r |= ((u64)(lo + hi) & 0xffffffffu) << (32u * k);
    }
    return r;
#endif
}

static inline u64 xb_psadbw(u64 a, u64 b)
{
#ifdef XB_SIMD
    return xb_lo(_mm_sad_epu8(xb_m64(a), xb_m64(b)));
#else
    u32 i;
    u64 s = 0;
    for (i = 0; i < 64u; i += 8u) {
        u64 x = (a >> i) & 0xffu, y = (b >> i) & 0xffu;
        s += x > y ? x - y : y - x;
    }
    return s;
#endif
}

static inline u64 xb_pshufw(u64 b, u32 imm)
{
    u32 k;
    u64 r = 0;
    for (k = 0; k < 4u; k++) r |= ((b >> (16u * ((imm >> (2u * k)) & 3u))) & 0xffffu) << (16u * k);
    return r;
}

/* Translated PSHUFW always supplies an immediate. Keep the scalar
 * function above for callers that need a runtime control byte. */
#ifdef XB_SIMD
#define XB_PSHUFW(b, imm) xb_lo(_mm_shufflelo_epi16(xb_m64(b), (int)(imm)))
#else
#define XB_PSHUFW(b, imm) xb_pshufw(b, imm)
#endif

static inline u32 xb_pmovmskb(u64 a)
{
#ifdef XB_SIMD
    return (u32)_mm_movemask_epi8(xb_m64(a));
#else
    u32 i, r = 0;
    for (i = 0; i < 8u; i++) r |= (u32)((a >> (8u * i + 7u)) & 1u) << i;
    return r;
#endif
}

/* SSE2 uses the same integer operations on two halves, without touching
   MMX tags. An unpack consumes one half and a shift takes one 64-bit count. */
static inline u64 xb_xhalf(const u32 *x) { return x[0] | ((u64)x[1] << 32); }
static inline void xb_xset(u32 *d, u64 lo, u64 hi)
{
    d[0] = (u32)lo;
    d[1] = (u32)(lo >> 32);
    d[2] = (u32)hi;
    d[3] = (u32)(hi >> 32);
}

static inline u64 xb_rd64(u32 p) { return ((u64)rd32(p + 4u) << 32) | rd32(p); }
static inline void xb_wr64(u32 p, u64 v)
{
    wr32(p, (u32)v);
    wr32(p + 4u, (u32)(v >> 32));
}

/* PSHUFB indexes the entire register, even when producing just one half. */
static inline u64 xb_pshufb(u64 lo, u64 hi, u64 control, u32 mask)
{
    u64 result = 0;
    for (u32 i = 0; i < 64; i += 8) {
        u32 c = (u32)(control >> i), k = c & mask;
        if (!(c & 128u))
            result |= (((k < 8u ? lo : hi) >> (8u * (k & 7u))) & 255u) << i;
    }
    return result;
}

static inline u64 xb_phaddw(u64 lo, u64 hi)
{
    u64 result = 0;
    for (u32 i = 0; i < 4; ++i) {
        u32 pair = (u32)((i < 2 ? lo : hi) >> ((i & 1u) * 32));
        result |= (u64)((pair + (pair >> 16)) & 65535u) << (16 * i);
    }
    return result;
}

static inline void xb_pmovbd(u32 *d, u32 src, u32 sign)
{
    for (u32 k = 0; k < 4; ++k)
        d[k] = (((src >> (8 * k)) & 255u) ^ sign) - sign;
}

static inline u64 xb_pmulld(u64 a, u64 b)
{
    return (u32)(a * b) | ((a >> 32) * (b >> 32) << 32);
}

static inline void xb_shuffle(u32 *d, u64 lo, u64 hi, u32 imm)
{
    u32 x[4];
    xb_xset(x, lo, hi);
    for (u32 k = 0; k < 4; ++k) d[k] = x[(imm >> (2u * k)) & 3u];
}

static inline void xb_slide(u32 *d, u64 lo, u64 hi, u32 n, u32 kind)
{
    u8 v[48] = {0};
    memcpy(v + 16, d, 16);
    if (kind == 2u) {
        memcpy(v, &lo, 8);
        memcpy(v + 8, &hi, 8);
    }
    if (n >= (kind == 2u ? 32u : 16u)) memset(d, 0, 16);
    else memcpy(d, v + (kind == 2u ? n : kind ? 16u - n : 16u + n), 16);
}

/* Implicit string lengths stop at the first zero. Equal ordered ignores
   lanes that would lie beyond the end of the second register. */
static inline u32 xb_pcmpistri(const u32 *a, u64 lo, u64 hi, u32 ctrl, u32 *index)
{
    s32 x[16], y[16];
    u32 w = (ctrl & 1u) ? 16u : 8u, n = 128u / w, l = n, r = n, mask = 0;
    u64 b[2] = {lo, hi};
    for (u32 i = 0; i < n; i++) {
        u32 p = i * w;
        u32 u = (a[p / 32] >> (p % 32)) & (u32)xb_lmask(w);
        u32 v = (u32)(b[p / 64] >> (p % 64)) & (u32)xb_lmask(w);
        x[i] = ctrl & 2u ? (s32)xb_lsx(u, w) : (s32)u;
        y[i] = ctrl & 2u ? (s32)xb_lsx(v, w) : (s32)v;
        if (!u && l == n) l = i;
        if (!v && r == n) r = i;
    }
    for (u32 j = 0; j < n; ++j) {
        u32 hit = 0;
        switch (ctrl & 12u) {
        case 0:
            for (u32 i = 0; i < l && j < r; ++i) hit |= (u32)(x[i] == y[j]);
            break;
        case 4:
            for (u32 i = 1; i < l && j < r; i += 2)
                hit |= (u32)(x[i-1] <= y[j] && y[j] <= x[i]);
            break;
        case 8: hit = (u32)(j < l && j < r ? x[j] == y[j] : j >= l && j >= r); break;
        default:
            hit = 1;
            for (u32 i = 0; i < l && i + j < n; i++)
                if (i + j >= r || x[i] != y[i+j]) hit = 0;
        }
        if ((ctrl & 16u) && (!(ctrl & 32u) || j < r)) hit ^= 1u;
        mask |= hit << j;
    }
    *index = !mask ? n : (ctrl & 64u) ? xb_bsr(mask) : xb_bsf(mask);
    return (u32)(mask != 0) | ((mask & 1u) << 1) | ((u32)(r < n) << 2) | ((u32)(l < n) << 3);
}

static inline u64 xb_pabsd(u64 b)
{
    u32 x = (u32)b, y = (u32)(b >> 32);
    return (x >> 31 ? 0u - x : x) | ((u64)(y >> 31 ? 0u - y : y) << 32);
}

/* AMD 3DNow! (21928), indexed by the actual trailing opcode. Denormals
   are signed zero. Model both estimates with 15 significant bits. */
static inline u32 xb_pf_flush(u32 u)
{
    return (u & 0x7f800000u) ? u : u & 0x80000000u;
}

static inline u32 xb_pf_lane(u32 a, u32 b, u32 op)
{
    if (op == 0x0du) { /* PI2FD truncates excess low bits before conversion. */
        u32 mag = b >> 31 ? 0u - b : b;
        if (mag >= 0x1000000u) mag &= ~((1u << (xb_bsr(mag) - 23u)) - 1u);
        return xb_cvtsi2ss(b >> 31 ? 0u - mag : mag);
    }
    a = xb_pf_flush(a);
    b = xb_pf_flush(b);
    switch (op) {
    case 0x1d: return xb_f(b) >= 2147483648.0f ? 0x7fffffffu : xb_cvttss2si(b);
    case 0x90: return xb_cmpss(b, a, 2u);
    case 0xa0: return xb_cmpss(b, a, 1u);
    case 0xb0: return xb_cmpss(a, b, 0u);
    case 0x94: return xb_minss(a, b);
    case 0xa4: return xb_maxss(a, b);
    case 0x96:
    case 0x97: {
        u32 mag = b & 0x7fffffffu, sign = b & 0x80000000u;
        if (!mag) return sign | 0x7f7fffffu;
        u32 v = xb_divss(0x3f800000u, op == 0x97u ? xb_sqrtss(mag) : mag);
        if (v < 0x7f000000u) v = (v + 256u) & ~511u;
        return sign | v;
    }
    case 0xa6: return xb_u((float)(2.0 - (double)xb_f(a) * xb_f(b)));
    case 0xa7: return xb_u((float)((3.0 - (double)xb_f(a) * xb_f(b)) * 0.5));
    case 0x9a: return xb_subss(a, b);
    case 0xaa: return xb_subss(b, a);
    case 0x9e: return xb_addss(a, b);
    default: return xb_mulss(a, b); /* PFMUL and PFRCPIT2 */
    }
}

static inline u64 xb_pf(u64 a, u64 b, u32 op)
{
    if (op == 0xbbu) return (b >> 32) | (b << 32);
    u32 old = _mm_getcsr();
    _mm_setcsr(0x9fc0u);
    u32 lo, hi;
    if (op == 0xaeu || op == 0x8au || op == 0x8eu) {
        lo = xb_pf_lane((u32)a, (u32)(a >> 32), op == 0xaeu ? 0x9eu : 0x9au);
        hi = xb_pf_lane((u32)b, (u32)(b >> 32), op == 0x8au ? 0x9au : 0x9eu);
    } else {
        lo = xb_pf_lane((u32)a, (u32)b, op);
        hi = (op == 0x96u || op == 0x97u) ? lo : xb_pf_lane((u32)(a >> 32), (u32)(b >> 32), op);
    }
    _mm_setcsr(old);
    return lo | ((u64)hi << 32);
}

#endif
