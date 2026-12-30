/* A synchronous texture render. Coordinates are inclusive guest pixels, pitch is in bytes.
 * Nearest existing: pvr_read_frame reads a scaled display, after presentation processing. */
#ifndef PVR_RTT_H
#define PVR_RTT_H

#include "pvr.h"

#define PVR_FB_TEXTURE (1u << 24)
typedef struct PvrTarget {
    u32 sof, ctrl, pitch;
    u32 x0, y0, x1, y1;
} PvrTarget;

/* Latch the write registers together at STARTRENDER, before processing any lists. */
static __inline PvrTarget pvr_fb_target(const volatile u32 *pvr)
{
    u32 x = pvr[0x68 / 4], y = pvr[0x6c / 4];
    PvrTarget target = {pvr[0x60 / 4], pvr[0x48 / 4], (pvr[0x4c / 4] & 511u) * 8u,
                        x & 2047u, y & 1023u, (x >> 16) & 2047u, (y >> 16) & 1023u};
    return target;
}

int pvr_target_valid(const PvrTarget *t);
int pvr_target_store(const PvrTarget *t, const u8 *rgba, u32 row_pitch);
void pvr_target_clip(PvrTarget *t); /* intersect a surface with the SDK's current pixel clip */
int pvr_render_texture(const PvrPass *pass, const PvrTarget *target);

#endif
