#ifndef XBP_INLINE_MEM_H
#define XBP_INLINE_MEM_H

#include <string.h>
#include "xbp_ram_fast.h"

extern u16 xbp_direct_span[1u << 20];

/* One comparison, including unaligned accesses across a page boundary.
 * Only ordinary identity pages have a span. Keep using write-watched RAM. */
static __forceinline int xbp_direct_ram(u32 a, u32 width)
{
    return (a & 4095u) + width <= xbp_direct_span[a >> 12];
}

/* memcpy preserves the reference accessors' unaligned, little-endian loads and stores. */
static __forceinline u32 xbp_rd8(u32 a)
{
    return xbp_direct_ram(a, 1u) ? xbp_mem[a] : rd8(a);
}

static __forceinline u32 xbp_rd16(u32 a)
{
    u16 value;
    if (!xbp_direct_ram(a, 2u)) return rd16(a);
    memcpy(&value, xbp_mem + a, sizeof value);
    return value;
}

static __forceinline u32 xbp_rd32(u32 a)
{
    u32 value;
    if (!xbp_direct_ram(a, 4u)) return rd32(a);
    memcpy(&value, xbp_mem + a, sizeof value);
    return value;
}

static __forceinline void xbp_wr8(u32 a, u32 v)
{
    if (xbp_direct_ram(a, 1u)) xbp_mem[a] = (u8)v;
    else wr8(a, v);
}

static __forceinline void xbp_wr16(u32 a, u32 v)
{
    u16 value = (u16)v;
    if (xbp_direct_ram(a, 2u)) memcpy(xbp_mem + a, &value, sizeof value);
    else wr16(a, v);
}

static __forceinline void xbp_wr32(u32 a, u32 v)
{
    if (xbp_direct_ram(a, 4u)) memcpy(xbp_mem + a, &v, sizeof v);
    else wr32(a, v);
}

#define rd8 xbp_rd8
#define rd16 xbp_rd16
#define rd32 xbp_rd32
#define wr8 xbp_wr8
#define wr16 xbp_wr16
#define wr32 xbp_wr32

#endif
