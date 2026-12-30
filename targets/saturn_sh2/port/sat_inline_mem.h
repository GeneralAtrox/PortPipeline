/* Port-only fast paths for plain, aligned work RAM. The read and write counts, the poll every 65,536th read and each
 * page's write generation stay as the bus keeps them. A plain work RAM read leaves out the ring of last reads
 * (sat_rd_ring): the one test that acts on it (sat_sys.c on_sound) runs inside an ordinary read, which records itself,
 * and --time-trace and --profile clear sat_rd_mask, which sends every read to the bus. So do a poll boundary, the
 * cache-through view, a misaligned address and hardware, sound RAM included.
 *
 * Three families, chosen by the nativiser from what the source shows. sat_inline_high_*: the stack (r15) and constant high
 * work RAM addresses, one bank test. sat_inline_low_*: constant low work RAM addresses. sat_inline_*: any other pointer,
 * which tests high work RAM first and then low, and counts once for either. */
#ifndef SAT_INLINE_MEM_H
#define SAT_INLINE_MEM_H

#include <intrin.h>
#include "sat_sys.h"
#include "sat_wram.h"

/* the host address of a counted read, or NULL: the bus makes it */
static __forceinline const u8 *sat_inline_high_read(u32 address, u32 width)
{
    return SAT_PLAIN_H(address, width) && sat_read_counts(1) ? sat_wram_h + SAT_WRAM_AT(address) : NULL;
}
static __forceinline const u8 *sat_inline_low_read(u32 address, u32 width)
{
    return SAT_PLAIN_L(address, width) && sat_read_counts(1) ? sat_wram_l + SAT_WRAM_AT(address) : NULL;
}
static __forceinline const u8 *sat_inline_read(u32 address, u32 width)
{
    const u8 *bank = SAT_PLAIN_H(address, width) ? sat_wram_h : sat_wram_l;
    if (bank == sat_wram_l && !SAT_PLAIN_L(address, width)) return NULL;
    return sat_read_counts(1) ? bank + SAT_WRAM_AT(address) : NULL;
}

/* the host address of a counted write, its page marked as written, or NULL */
static __forceinline u8 *sat_inline_high_write(u32 address, u32 width)
{
    u32 at = SAT_WRAM_AT(address);
    if (!SAT_PLAIN_H(address, width)) return NULL;
    ++sat_wr_n;
    ++sat_wram_gen[at >> SAT_WRAM_PAGE];
    return sat_wram_h + at;
}
static __forceinline u8 *sat_inline_low_write(u32 address, u32 width)
{
    u32 at = SAT_WRAM_AT(address);
    if (!SAT_PLAIN_L(address, width)) return NULL;
    ++sat_wr_n;
    ++sat_wram_gen[SAT_WRAM_PAGES + (at >> SAT_WRAM_PAGE)];
    return sat_wram_l + at;
}
static __forceinline u8 *sat_inline_write(u32 address, u32 width)
{
    u8 *ram = sat_inline_high_write(address, width);
    return ram ? ram : sat_inline_low_write(address, width);
}

/* the accessors over one pair above: bank is sat_inline_, sat_inline_high_ or sat_inline_low_ */
#define SAT_INLINE_ACCESSORS(bank) \
    static __forceinline u8 bank##rd8(u32 address) \
    { \
        const u8 *ram = bank##read(address, 1); \
        return ram ? *ram : rd8(address); \
    } \
    static __forceinline u16 bank##rd16(u32 address) \
    { \
        const u8 *ram = bank##read(address, 2); \
        return ram ? _byteswap_ushort(*(const u16 *)ram) : rd16(address); \
    } \
    static __forceinline u32 bank##rd32(u32 address) \
    { \
        const u8 *ram = bank##read(address, 4); \
        return ram ? _byteswap_ulong(*(const u32 *)ram) : rd32(address); \
    } \
    static __forceinline u32 bank##sx8(u32 address) { return (u32)(s32)(s8)bank##rd8(address); } \
    static __forceinline u32 bank##sx16(u32 address) { return (u32)(s32)(s16)bank##rd16(address); } \
    static __forceinline void bank##wr8(u32 address, u8 value) \
    { \
        u8 *ram = bank##write(address, 1); \
        if (ram) *ram = value; \
        else wr8(address, value); \
    } \
    static __forceinline void bank##wr16(u32 address, u16 value) \
    { \
        u8 *ram = bank##write(address, 2); \
        if (ram) *(u16 *)ram = _byteswap_ushort(value); \
        else wr16(address, value); \
    } \
    static __forceinline void bank##wr32(u32 address, u32 value) \
    { \
        u8 *ram = bank##write(address, 4); \
        if (ram) *(u32 *)ram = _byteswap_ulong(value); \
        else wr32(address, value); \
    }

SAT_INLINE_ACCESSORS(sat_inline_)
SAT_INLINE_ACCESSORS(sat_inline_high_)
SAT_INLINE_ACCESSORS(sat_inline_low_)

#endif
