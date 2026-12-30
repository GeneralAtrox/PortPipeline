/* Bit-preserving SSE1 loads/stores. Split accesses in guest order when a
 * vector crosses a mapping or touches a device. */
#ifndef XBP_PACKED_H
#define XBP_PACKED_H
#include <emmintrin.h>
#include "xbp_inline_mem.h"
#include "xb_sse.h"

static __forceinline __m128 xbp_vec(const u32 *src)
{
    __m128 v;
    memcpy(&v, src, sizeof v);
    return v;
}

static __forceinline void xbp_put_ps(u32 *dst, __m128 v)
{
    memcpy(dst, &v, sizeof v);
}

static __forceinline __m128 xbp_direct_ps(u32 addr)
{
    __m128 v;
    memcpy(&v, xbp_mem + XBP_OFFSET(addr), sizeof v);
    return v;
}

static __forceinline __m128 xbp_direct_ss(u32 addr)
{
    __m128 v = _mm_setzero_ps();
    memcpy(&v, xbp_mem + XBP_OFFSET(addr), 4);
    return v;
}

static __forceinline __m128 xbp_read_ss(u32 addr)
{
    __m128 v = _mm_setzero_ps();
    u32 word = rd32(addr);
    memcpy(&v, &word, 4);
    return v;
}

static __forceinline __m128 xbp_read_ps(u32 addr)
{
    __m128 v;
    if (xbp_direct_ram(addr, sizeof v)) memcpy(&v, xbp_mem + XBP_OFFSET(addr), sizeof v);
    else {
        u32 words[4];
        for (u32 i = 0; i < 4; i++) words[i] = rd32(addr + 4u * i);
        memcpy(&v, words, 16);
    }
    return v;
}

static __forceinline void xbp_write_ps(u32 addr, const u32 *src)
{
    if (xbp_direct_ram(addr, 16u)) xbp_dirty_offset(XBP_OFFSET(addr), 16), memcpy(xbp_mem + XBP_OFFSET(addr), src, 16);
    else for (u32 i = 0; i < 4; i++) wr32(addr + 4u * i, src[i]);
}

/* A NaN result requires the guest's operand priority and quieting rule.
 * Keep finite operations packed and use the existing scalar rule on faults. */
#define XBP_PACKED_OP(op) \
    static __forceinline __m128 xbp_##op##ps(__m128 a, __m128 b) \
    { \
        __m128 v = _mm_##op##_ps(a, b); \
        if (_mm_movemask_ps(_mm_cmpunord_ps(v, v))) { \
            u32 x[4], y[4]; \
            xbp_put_ps(x, a); xbp_put_ps(y, b); \
            for (u32 i = 0; i < 4; i++) x[i] = xb_##op##ss(x[i], y[i]); \
            v = xbp_vec(x); \
        } \
        return v; \
    }
XBP_PACKED_OP(mul)
XBP_PACKED_OP(add)
XBP_PACKED_OP(sub)
XBP_PACKED_OP(div)
#undef XBP_PACKED_OP

static __forceinline u32 xbp_low_ss(__m128 v)
{
    return (u32)_mm_cvtsi128_si32(_mm_castps_si128(v));
}

#define XBP_SCALAR_OP(op) \
    static __forceinline __m128 xbp_##op##ss(__m128 a, __m128 b) \
    { \
        __m128 v = _mm_##op##_ss(a, b); \
        if (xb_isnan(xbp_low_ss(v))) { \
            u32 word = xb_##op##ss(xbp_low_ss(a), xbp_low_ss(b)); \
            memcpy(&v, &word, 4); \
        } \
        return v; \
    }
XBP_SCALAR_OP(mul)
XBP_SCALAR_OP(add)
XBP_SCALAR_OP(sub)
XBP_SCALAR_OP(div)
#undef XBP_SCALAR_OP

static __forceinline __m128 xbp_shuffle_src(u32 addr, u32 a, u32 b)
{
    u32 words[4] = {0};
    u32 first = a < b ? a : b, last = a < b ? b : a;
    words[first] = rd32(addr + first * 4);
    if (first != last) words[last] = rd32(addr + last * 4);
    return xbp_vec(words);
}

static __forceinline void xbp_store_ps(u32 address, __m128 v)
{
    u32 bits[4];
    memcpy(bits, &v, sizeof bits);
    xbp_write_ps(address, bits);
}
#endif
