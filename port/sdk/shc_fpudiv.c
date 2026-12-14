/* SHC double-precision division helpers. The result travels in FPUL and
 * the signed helper preserves r0 for callers computing the remainder.
 * Binary64 carries enough precision for each 32-bit quotient. Model the
 * truncation with integer division and handle FTRC saturation explicitly. */
#include "platform.h"

extern u32 port_sh4_fpul;

u32 Shc_FpuDivS(u32 r0, s32 dividend, s32 divisor)
{
    if (!divisor)
        port_sh4_fpul = dividend > 0 ? 0x7fffffffu : 0x80000000u;
    else if (divisor == -1 && (u32)dividend == 0x80000000u)
        port_sh4_fpul = 0x7fffffffu;
    else
        port_sh4_fpul = (u32)(dividend / divisor);
    return r0;
}

u32 Shc_FpuDivU(u32 r0, u32 dividend, u32 divisor)
{
    /* The unsigned helper bypasses conversion for both zero and one. */
    port_sh4_fpul = divisor > 1u ? dividend / divisor : dividend;
    return r0;
}
