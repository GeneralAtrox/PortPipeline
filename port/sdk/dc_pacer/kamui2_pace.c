/* The kit's kamui2_scene.c setter with its two driver fields addressed
 * through the matched literal. These offsets are part of the signature.
 * Flip reads the unscaled request and commits the fractional carry. */
#include "dc_native.h"

u32 dc_kamui2_pace(s32 count)
{
    u32 interval = (u32)count;
    if (count <= 0) {
        interval = 0u - interval;
        wr32(DC_SLOT_0 + 0x82cu, interval + 1u);
    }
    wr32(DC_SLOT_0 + 0x7f4u, interval - 1u);
    dc_rate_count(interval ? interval : 1u);
    return 0;
}
