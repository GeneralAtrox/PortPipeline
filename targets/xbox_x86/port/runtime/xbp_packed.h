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
    memcpy(&v, xbp_mem + addr, sizeof v);
    return v;
}

static __forceinline __m128 xbp_direct_ss(u32 addr)
{
    __m128 v = _mm_setzero_ps();
    memcpy(&v, xbp_mem + addr, 4);
    return v;
}

static __forceinline __m128 xbp_read_ss(u32 addr)
{
    __m128 v = _mm_setzero_ps();
    v.m128_u32[0] = rd32(addr);
    return v;
}

static __forceinline __m128 xbp_read_ps(u32 addr)
{
    __m128 v;
    if (xbp_direct_ram(addr, sizeof v)) memcpy(&v, xbp_mem + addr, sizeof v);
    else for (u32 i = 0; i < 4; i++) v.m128_u32[i] = rd32(addr + 4u * i);
    return v;
}

static __forceinline void xbp_write_ps(u32 addr, const u32 *src)
{
    if (xbp_direct_ram(addr, 16u)) memcpy(xbp_mem + addr, src, 16);
    else for (u32 i = 0; i < 4; i++) wr32(addr + 4u * i, src[i]);
}

/* A NaN result requires the guest's operand priority and quieting rule.
 * Keep finite operations packed and use the existing scalar rule on faults. */
#define XBP_PACKED_OP(op) \
    static __forceinline __m128 xbp_##op##ps(__m128 a, __m128 b) \
    { \
        __m128 v = _mm_##op##_ps(a, b); \
        if (_mm_movemask_ps(_mm_cmpunord_ps(v, v))) \
            for (u32 i = 0; i < 4; i++) v.m128_u32[i] = xb_##op##ss(a.m128_u32[i], b.m128_u32[i]); \
        return v; \
    }
XBP_PACKED_OP(mul)
XBP_PACKED_OP(add)
XBP_PACKED_OP(sub)
XBP_PACKED_OP(div)
#undef XBP_PACKED_OP
#endif
