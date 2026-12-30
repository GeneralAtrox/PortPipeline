#ifndef XBP_RAM_FAST_H
#define XBP_RAM_FAST_H

#include "xb_rt.h"

#define XBP_RAM_SIZE 0x04000000u
extern u8 *xbp_mem;
#include <stddef.h>
#include "xbp_dirty.h"
#ifndef XBP_GPU_REPLAY
extern u32 xbp_vm_alias[];
#endif

/* Only ordinary low RAM. The full access must fit, and the null page is excluded. */
static __forceinline int xbp_low_ram(u32 a, u32 width)
{
    if (a - 0x10000u > XBP_RAM_SIZE - 0x10000u - width) return 0;
#ifndef XBP_GPU_REPLAY
    if (xbp_vm_alias[a >> 12] || xbp_vm_alias[(a + width - 1u) >> 12]) return 0;
#endif
    return 1;
}

#endif
