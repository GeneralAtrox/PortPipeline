/* Port-only fast paths for plain, aligned work RAM. Preserve the bus read
 * history and counters. Use the ordinary accessor at a poll boundary and for
 * cache-through, misaligned, or hardware addresses. */
#ifndef SAT_INLINE_MEM_H
#define SAT_INLINE_MEM_H

#include <intrin.h>
#include <string.h>
#include "sat_sys.h"

u32 *sat_mem_reads_at(void);

static __forceinline u8 *sat_inline_ram(u32 address, u32 width)
{
    if (address & (width - 1u)) return NULL;
    if (address - SAT_WRAM_H_BASE < 0x02000000u)
        return sat_ram_h() + (address & (SAT_WRAM_SIZE - 1u));
    if (address - SAT_WRAM_L_BASE < SAT_WRAM_SIZE)
        return sat_ram_l() + (address - SAT_WRAM_L_BASE);
    return NULL;
}

static __forceinline int sat_inline_record_read(u32 address)
{
    u32 *reads = sat_mem_reads_at();
    if (((*reads + 1u) & 0xffffu) == 0) return 0;
    sat_rd_ring[sat_rd_n++ & 7u] = address;
    ++*reads;
    return 1;
}

static __forceinline u8 sat_inline_rd8(u32 address)
{
    const u8 *ram = sat_inline_ram(address, 1);
    return ram && sat_inline_record_read(address) ? *ram : rd8(address);
}

static __forceinline u16 sat_inline_rd16(u32 address)
{
    const u8 *ram = sat_inline_ram(address, 2);
    u16 value;
    if (!ram || !sat_inline_record_read(address)) return rd16(address);
    memcpy(&value, ram, sizeof value);
    return _byteswap_ushort(value);
}

static __forceinline u32 sat_inline_rd32(u32 address)
{
    const u8 *ram = sat_inline_ram(address, 4);
    u32 value;
    if (!ram || !sat_inline_record_read(address)) return rd32(address);
    memcpy(&value, ram, sizeof value);
    return _byteswap_ulong(value);
}

static __forceinline u32 sat_inline_sx8(u32 address)
{
    return (u32)(s32)(s8)sat_inline_rd8(address);
}

static __forceinline u32 sat_inline_sx16(u32 address)
{
    return (u32)(s32)(s16)sat_inline_rd16(address);
}

static __forceinline void sat_inline_wr8(u32 address, u8 value)
{
    u8 *ram = sat_inline_ram(address, 1);
    if (!ram) {
        wr8(address, value);
        return;
    }
    ++sat_wr_n;
    *ram = value;
}

static __forceinline void sat_inline_wr16(u32 address, u16 value)
{
    u8 *ram = sat_inline_ram(address, 2);
    if (!ram) {
        wr16(address, value);
        return;
    }
    ++sat_wr_n;
    value = _byteswap_ushort(value);
    memcpy(ram, &value, sizeof value);
}

static __forceinline void sat_inline_wr32(u32 address, u32 value)
{
    u8 *ram = sat_inline_ram(address, 4);
    if (!ram) {
        wr32(address, value);
        return;
    }
    ++sat_wr_n;
    value = _byteswap_ulong(value);
    memcpy(ram, &value, sizeof value);
}

#endif
