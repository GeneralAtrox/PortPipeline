/* Dense binary32 expressions in xbp_x87_block.py. All writes, including
 * popped register images, are deferred until the block can commit. */
#ifndef XBP_X87_BLOCK_H
#define XBP_X87_BLOCK_H
#include <float.h>
#include <math.h>
#include "xbp_inline_mem.h"

extern u8 *xbp_vm;
extern u32 xbp_vm_frame[];

/* Guard the whole expression before reading or committing any operands.
 * A virtual span must stay in one committed page. Its physical alias is
 * excluded by xbp_direct_ram, preserving the guest-address overlap checks. */
static __forceinline int xbp_block_span(u32 address, u32 width)
{
    u32 off = address - XBP_RAM_SIZE;
    return xbp_direct_ram(address, width) ||
           (off < XBP_RAM_SIZE && width <= 4096u - (off & 4095u) && xbp_vm_frame[off >> 12]);
}

static __forceinline u8 *xbp_block_address(u32 address)
{
    return address < XBP_RAM_SIZE ? xbp_mem + address : xbp_vm + (address - XBP_RAM_SIZE);
}

static __forceinline u32 xbp_block_read(u32 address)
{
    u32 word;
    memcpy(&word, xbp_block_address(address), sizeof word);
    return word;
}

static __forceinline void xbp_block_write(u32 address, u32 word)
{
    memcpy(xbp_block_address(address), &word, sizeof word);
}

static __forceinline u32 xbp_block_c1(double x, double y, double z)
{
    double error = fabs(x) >= fabs(y) ? y - (z - x) : x - (z - y);
    return error && ((error < 0) != (z < 0)) ? XF_C1 : 0u;
}

static __forceinline float xbp_block_input(u32 bits, u32 *bad)
{
    float f;
    u32 magnitude = bits & 0x7fffffffu;
    *bad |= magnitude && magnitude - 0x800000u >= 0x7f000000u;
    memcpy(&f, &bits, sizeof f);
    return f;
}

static __forceinline u32 xbp_block_store(double x, u32 *bad)
{
    float f = (float)x;
    u32 bits;
    *bad |= x != 0 && (fabs(x) < FLT_MIN || fabs(x) > FLT_MAX);
    memcpy(&bits, &f, sizeof bits);
    return bits;
}

static __forceinline XbF80 xbp_block_ext(double x)
{
    u64 bits;
    XbF80 v;
    memcpy(&bits, &x, sizeof bits);
    v.se = (u32)(bits >> 48) & 0x8000u;
    v.sig = 0;
    if (bits << 1) {
        v.se |= (u32)((bits >> 52) & 2047u) + 15360u;
        v.sig = (bits << 11) | (1ull << 63);
    }
    return v;
}
#endif
