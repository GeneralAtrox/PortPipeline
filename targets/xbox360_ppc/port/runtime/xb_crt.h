/* Included only in signature-matched translated units. Writes go through
 * the same MEM_WRITE_WATCH allocation as wr8/wr64. */
#ifndef XB_CRT_H
#define XB_CRT_H
#include "tc_rt.h"
#include <math.h>
#include <string.h>

int xb_mem_readable(u32 address, u32 size);
extern __declspec(thread) u32 tc_sp;
extern int xb_vmx_mode;

static __forceinline int xb_crt_span(u32 a, u32 n)
{
    return n && n <= 0x20000000u - (a & 0x1fffffffu) && xb_mem_readable(tc_port_address(a), n);
}

static __forceinline int xb_crt_copy(u32 d, u32 s, u32 n, int backwards)
{
    if (!xb_crt_span(d, n) || !xb_crt_span(s, n)) return 0;
    u32 dst = tc_port_address(d), src = tc_port_address(s);
    int overlap = dst > src ? dst - src < n : src - dst < n;
    if (overlap && (!backwards || dst < src)) return 0;
    if (backwards) memmove(tc_base + dst, tc_base + src, n);
    else memcpy(tc_base + dst, tc_base + src, n);
    return 1;
}

/* The VMX loop leaves eight vectors and address registers live. Run its
 * last iteration in the original code. Never shorten an overlapping copy. */
static __forceinline u32 xb_crt_blocks(u32 dst, u32 src, u32 n)
{
    if (n < 256u || (dst & 127u) || (src & 15u) || !xb_crt_span(dst, n) || !xb_crt_span(src, n)) return 0;
    u32 d = tc_port_address(dst), s = tc_port_address(src);
    if ((d > s ? d - s : s - d) < n) return 0;
    u32 skip = (n & ~127u) - 128u;
    return xb_crt_copy(dst, src, skip, 0) ? skip : 0;
}

static __forceinline u64 xb_crt_compare(u32 a, u32 b, u32 n)
{
    const u8 *p = tc_base + tc_port_address(a), *q = tc_base + tc_port_address(b);
    /* Host memcmp guarantees only the sign. Return the exact guest difference. */
    while (n >= 16u) {
        __m128i x = _mm_loadu_si128((const __m128i *)p);
        __m128i y = _mm_loadu_si128((const __m128i *)q);
        unsigned mask = (unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(x, y));
        if (mask != 65535u) break;
        p += 16; q += 16; n -= 16;
    }
    while (n && *p == *q) { ++p; ++q; --n; }
    return n ? (u64)*p - (u64)*q : 0;
}

/* Leave the last byte live in the guest swap loop. Two mapped addresses
 * may alias even when the guest pointers are far apart. */
static __forceinline u32 xb_swap_prefix(u32 a, u32 b, u32 n)
{
    if (n <= 1 || !xb_crt_span(a, n) || !xb_crt_span(b, n)) return 0;
    u32 x = tc_port_address(a), y = tc_port_address(b);
    if ((x > y ? x-y : y-x) < n) return 0;
    u8 *p = tc_base+x, *q = tc_base+y;
    u32 i = 0;
    for (; n-i > 16; i += 16) {
        __m128i v = _mm_loadu_si128((const __m128i *)(p+i));
        _mm_storeu_si128((__m128i *)(p+i), _mm_loadu_si128((const __m128i *)(q+i)));
        _mm_storeu_si128((__m128i *)(q+i), v);
    }
    for (; i < n-1; ++i) {
        u8 tmp = p[i];
        p[i] = q[i];
        q[i] = tmp;
    }
    return i;
}

/* Keep XDK range reduction, coefficient loads and Horner order. Only
 * ordinary results can skip the PPC NaN priority and quieting rules. */
static __forceinline f64 xb_crt_madd(f64 a, f64 c, f64 b)
{
#if TC_FMA_FUSED
    f64 r = fma(a, c, b);
#else
    f64 r = a * c + b;
#endif
    return r == r ? r : ppc_fmadd(a, c, b);
}
#endif
