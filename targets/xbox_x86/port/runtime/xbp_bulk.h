/* REP may cross multiple pages. Prove both host spans before touching
 * memory, comparing offsets after stripping KSEG (physical aliases). */
#ifndef XBP_BULK_H
#define XBP_BULK_H
#include "xbp_inline_mem.h"

static inline int xbp_bulk_span(u32 a, u32 bytes)
{
    if (!bytes || bytes > XBP_RAM_SIZE || a > ~0u - (bytes - 1u)) return 0;
    do {
        u32 step = 4096u - (a & 4095u);
        if (!xbp_direct_span[a >> 12]) return 0;
        if (bytes <= step) return 1;
        a += step;
        bytes -= step;
    } while (bytes);
    return 1;
}

static inline int xbp_bulk(u8 *mem, u32 dst, u32 src, u32 count, u32 width, int copy)
{
    u32 n = count * width, d = XBP_OFFSET(dst), s = XBP_OFFSET(src);
    if (count > XBP_RAM_SIZE / width || !xbp_bulk_span(dst, n)) return 0;
    if (copy) {
        if (!xbp_bulk_span(src, n) || (d < s + n && s < d + n)) return 0;
        memcpy(mem + d, mem + s, n);
    } else if (width == 1 || src == (src & 255u) * 0x01010101u) {
        memset(mem + d, (int)(src & 255u), n);
    } else {
        for (u32 i = 0; i < n; i += 4) memcpy(mem + d + i, &src, 4);
    }
    xbp_dirty_offset(d, n);
    return 1;
}

/* The main stack is permanently reserved. Recheck the effective address
 * after each ESP change (including arbitrary stack pivots and wrap). */
static __forceinline int xbp_main_stack(u32 a, u32 width)
{
    return (a & 0x7fffffffu) - 0x03d00000u <= 0x00100000u - width;
}
#endif
