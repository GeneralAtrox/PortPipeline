/* Dense binary32 expressions in xbp_x87_block.py. All writes, including
 * popped register images, are deferred until the block can commit. */
#ifndef XBP_X87_BLOCK_H
#define XBP_X87_BLOCK_H
#include <float.h>
#include <xmmintrin.h>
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
    return (address < 2u * XBP_RAM_SIZE && xbp_direct_ram(address, width)) ||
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
    xbp_dirty_offset(address, 4);
    memcpy(xbp_block_address(address), &word, sizeof word);
}

static __forceinline int xbp_block_free(const XbCpu *c, u32 depth)
{
    for (u32 i = 1; i <= depth; ++i)
        if (!(c->fempty & (1u << ((c->ftop - i) & 7u)))) return 0;
    return 1;
}

static __forceinline double xbp_block_round(double a, double b, double z, u32 *bad)
{
    /* A wide FILD operand or a result outside the normal binary32 range
     * needs the reference operation with x87 exponent range. */
    if ((double)(float)a != a || (double)(float)b != b ||
        (z && !(fabs(z) >= FLT_MIN && fabs(z) < 0x1p127))) *bad = 1;
    return (float)z;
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
