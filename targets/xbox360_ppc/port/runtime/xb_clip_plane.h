/* XDK 2099/2417 host D3D boundary. The renderer consumes device state
 * directly. Publish the equation first, followed by its dirty bit. */
#ifndef XB_CLIP_PLANE_H
#define XB_CLIP_PLANE_H
#include "xb_crt.h"

extern const u32 xb_clip_plane_pc;

static __forceinline int xb_clip_plane(const TcArgs *args, u64 *result)
{
    u32 device = (u32)args->r[0], index = (u32)args->r[1], src = (u32)args->r[2];
    if (!device || !src || index >= 6 || !xb_crt_span(device, 0x3290) || !xb_crt_span(src, 16))
        return 0;
    u32 dst = device + 0x3230 + 16*index;
    for (u32 i = 0; i < 16; i += 4) wr32(dst+i, rd32(src+i));
    wr64(device+0x30, rd64(device+0x30) | (1ull << (17-index)));
    *result = device;
    return 1;
}
#endif
