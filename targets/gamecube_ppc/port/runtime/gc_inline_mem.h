/* Nativised port functions read MEM1 directly, including unaligned bytes wholly inside RAM. The reference functions handle devices, unusual
 * addresses and stores observed by memory-watch or EFB copy tracking. */
#ifndef GC_INLINE_MEM_H
#define GC_INLINE_MEM_H

#include <intrin.h>
#include <string.h>
#include "gc_wgp.h"

/* Clang lays an early return out as the usual path and moves the access itself to the end of the function. The FIFO's
 * address is a constant wherever the game writes to it often: only those stores carry the append, others leave it to wr*. */
#ifdef __clang__
#define GC_RARE(x) __builtin_expect(!!(x), 0)
#define GC_KNOWN(x) __builtin_constant_p(x)
#define GC_CONSTANT(x) __builtin_constant_p(x)
#else
#define GC_RARE(x) (x)
#define GC_KNOWN(x) 1
#define GC_CONSTANT(x) 0
#endif

/* A constant byte that starts a command is nearly always one that does. */
#define GC_OPCODE(value) (sizeof(value) == 1u && GC_CONSTANT(value) && gc_wgp_first((u32)(value)))

static __forceinline u32 gc_inline_mem_offset(u32 a)
{
    /* The cached 0x80 and uncached 0xc0 windows alias. Keep physical addresses on rd/wr. */
    return (a & ~0x40000000u) - 0x80000000u;
}

static __forceinline int gc_inline_mem_writable(u32 offset, u32 width)
{
    /* An aligned store lies entirely in one page. A tracked tile needs marking even if the new bytes equal the old. */
    return offset < GC_MEM1_SIZE && !(offset & (width - 1u)) && !gc_traced_pages[offset >> GC_PAGE_BITS];
}

#define GC_MEM_WIDTH(width, type, endian) \
static __forceinline type gc_inline_rd##width(u32 a) \
{ \
    u32 offset = gc_inline_mem_offset(a); \
    type value; \
    if (GC_RARE(offset > GC_MEM1_SIZE - sizeof value)) return rd##width(a); \
    memcpy(&value, gc_mem1 + offset, sizeof value); \
    return endian(value); \
} \
static __forceinline void gc_inline_wr##width(u32 a, type value) \
{ \
    u32 offset = gc_inline_mem_offset(a); \
    if (GC_RARE(!gc_inline_mem_writable(offset, sizeof value))) { \
        if (GC_KNOWN(a) && sizeof value <= 4u && a == 0xCC008000u && gc_mem_watch_word != 0x0C008000u) { \
            ++gc_mmio_writes; \
            if (GC_OPCODE(value) ? !gc_wgp_open((u32)value) : !gc_wgp_payload((u32)value, sizeof value)) \
                gc_wgp_write((u32)value, sizeof value); \
            return; \
        } \
        wr##width(a, value); return; \
    } \
    value = endian(value); \
    memcpy(gc_mem1 + offset, &value, sizeof value); \
    gc_dirty_pages[offset >> GC_PAGE_BITS] = 1; \
}

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4127) /* the width and what is known of the address are constants here */
#endif
#define GC_MEM_BYTE(value) (value)
GC_MEM_WIDTH(8, u8, GC_MEM_BYTE)
GC_MEM_WIDTH(16, u16, _byteswap_ushort)
GC_MEM_WIDTH(32, u32, _byteswap_ulong)
GC_MEM_WIDTH(64, u64, _byteswap_uint64)
#undef GC_MEM_BYTE
#undef GC_MEM_WIDTH
#ifdef _MSC_VER
#pragma warning(pop)
#endif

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
    u64 x;
    memcpy(&x, &value, sizeof x);
    u32 exp = (u32)(x >> 52) & 0x7ffu;
    u32 word = (u32)(((x >> 32) & 0xc0000000u) | ((x >> 29) & 0x3fffffffu));
    gc_inline_wr32(a, exp - 874u <= 22u ? ppc_single_bits(value) : word);
}

static __forceinline void gc_inline_wrf64(u32 a, f64 value)
{
    union { u64 w; f64 f; } v;
    v.f = value;
    gc_inline_wr64(a, v.w);
}
#endif
