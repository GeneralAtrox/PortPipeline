/* Nativised port functions may access aligned MEM1 directly. The reference functions handle devices, unusual
 * addresses and stores observed by memory-watch or EFB copy tracking. */
#ifndef GC_INLINE_MEM_H
#define GC_INLINE_MEM_H

#include <intrin.h>
#include <string.h>
#include "gc.h"

extern u32 gc_mem_watch_word;

static __forceinline u32 gc_inline_mem_offset(u32 a)
{
    /* The cached 0x80 and uncached 0xc0 windows alias. Keep physical addresses on rd/wr. */
    return (a & ~0x40000000u) - 0x80000000u;
}

static __forceinline int gc_inline_mem_writable(u32 a, u32 offset, u32 width)
{
    /* Aligned stores lie entirely in one page. A tracked tile needs marking even if the new bytes equal the old. An
     * eight-byte store also covers the word after its address. */
    return offset < GC_MEM1_SIZE && !(offset & (width - 1u)) && (a & 0x3FFFFFFCu) != gc_mem_watch_word &&
           (width < 8u || ((a & 0x3FFFFFFCu) | 4u) != gc_mem_watch_word) && !gc_efb_pages[offset >> 12];
}

#define GC_MEM_WIDTH(width, type, endian) \
static __forceinline type gc_inline_rd##width(u32 a) \
{ \
    u32 offset = gc_inline_mem_offset(a); \
    type value; \
    if (offset >= GC_MEM1_SIZE || (offset & (sizeof value - 1u))) return rd##width(a); \
    memcpy(&value, gc_mem1 + offset, sizeof value); \
    return endian(value); \
} \
static __forceinline void gc_inline_wr##width(u32 a, type value) \
{ \
    u32 offset = gc_inline_mem_offset(a); \
    if (!gc_inline_mem_writable(a, offset, sizeof value)) { wr##width(a, value); return; } \
    value = endian(value); \
    memcpy(gc_mem1 + offset, &value, sizeof value); \
    gc_dirty_pages[offset >> GC_PAGE_BITS] = 1; \
}

#define GC_MEM_BYTE(value) (value)
GC_MEM_WIDTH(8, u8, GC_MEM_BYTE)
GC_MEM_WIDTH(16, u16, _byteswap_ushort)
GC_MEM_WIDTH(32, u32, _byteswap_ulong)
GC_MEM_WIDTH(64, u64, _byteswap_uint64)
#undef GC_MEM_BYTE
#undef GC_MEM_WIDTH

static __forceinline f32 gc_inline_rdf32(u32 a)
{
    union { u32 w; f32 f; } v;
    v.w = gc_inline_rd32(a);
    return v.f;
}

static __forceinline f64 gc_inline_rdf64(u32 a)
{
    union { u64 w; f64 f; } v;
    v.w = gc_inline_rd64(a);
    return v.f;
}

static __forceinline void gc_inline_wrf32(u32 a, f32 value)
{
    union { u32 w; f32 f; } v;
    v.f = value;
    gc_inline_wr32(a, v.w);
}

static __forceinline void gc_inline_wrf32d(u32 a, f64 value)
{
    gc_inline_wr32(a, ppc_single_bits(value));
}

static __forceinline void gc_inline_wrf64(u32 a, f64 value)
{
    union { u64 w; f64 f; } v;
    v.f = value;
    gc_inline_wr64(a, v.w);
}
#endif
