#ifndef XBP_INLINE_MEM_H
#define XBP_INLINE_MEM_H

#include <string.h>
#include "xbp_ram_fast.h"

extern u16 xbp_direct_span[1u << 20];

/* One comparison, including unaligned accesses across a page boundary.
 * Only identity pages and their ordinary KSEG views have spans. */
static __forceinline int xbp_direct_ram(u32 a, u32 width)
{
    return width <= 8192u && (a & 4095u) + width <= xbp_direct_span[a >> 12];
}

#define XBP_OFFSET(a) ((a) & 0x07ffffffu)

static __forceinline u32 xbp_mrd8(const u8 * __restrict _mem, int known, u32 a)
{
    u8 value;
    if (!known && !xbp_direct_ram(a, 1u)) return rd8(a);
    memcpy(&value, _mem + XBP_OFFSET(a), sizeof value);
    return value;
}

static __forceinline void xbp_mwr8(u8 * __restrict _mem, int known, u32 a, u32 v)
{
    u8 value = (u8)v;
    if (!known && !xbp_direct_ram(a, 1u)) { wr8(a, v); return; }
    xbp_dirty_offset(XBP_OFFSET(a), sizeof value);
    memcpy(_mem + XBP_OFFSET(a), &value, sizeof value);
}

static __forceinline u32 xbp_mrd16(const u8 * __restrict _mem, int known, u32 a)
{
    u16 value;
    if (!known && !xbp_direct_ram(a, 2u)) return rd16(a);
    memcpy(&value, _mem + XBP_OFFSET(a), sizeof value);
    return value;
}

static __forceinline void xbp_mwr16(u8 * __restrict _mem, int known, u32 a, u32 v)
{
    u16 value = (u16)v;
    if (!known && !xbp_direct_ram(a, 2u)) { wr16(a, v); return; }
    xbp_dirty_offset(XBP_OFFSET(a), sizeof value);
    memcpy(_mem + XBP_OFFSET(a), &value, sizeof value);
}

static __forceinline u32 xbp_mrd32(const u8 * __restrict _mem, int known, u32 a)
{
    u32 value;
    if (!known && !xbp_direct_ram(a, 4u)) return rd32(a);
    memcpy(&value, _mem + XBP_OFFSET(a), sizeof value);
    return value;
}

static __forceinline void xbp_mwr32(u8 * __restrict _mem, int known, u32 a, u32 v)
{
    u32 value = (u32)v;
    if (!known && !xbp_direct_ram(a, 4u)) { wr32(a, v); return; }
    xbp_dirty_offset(XBP_OFFSET(a), sizeof value);
    memcpy(_mem + XBP_OFFSET(a), &value, sizeof value);
}
#define rd8(a) xbp_mrd8(xbp_mem, 0, (a))
#define wr8(a,v) xbp_mwr8(xbp_mem, 0, (a), (v))
#define rd16(a) xbp_mrd16(xbp_mem, 0, (a))
#define wr16(a,v) xbp_mwr16(xbp_mem, 0, (a), (v))
#define rd32(a) xbp_mrd32(xbp_mem, 0, (a))
#define wr32(a,v) xbp_mwr32(xbp_mem, 0, (a), (v))
#endif
