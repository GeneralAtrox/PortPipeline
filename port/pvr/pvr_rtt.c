/* FB_W_CTRL packing for the 64-bit texture aperture. Kept independent of D3D so a
 * synthetic mapped surface exercises the same conversion and invalidation as a game. */
#include <string.h>
#include "pvr_rtt.h"

static u32 pixel_bytes(u32 mode)
{
    return mode < 4u ? 2u : mode == 4u ? 3u : mode < 7u ? 4u : 0u;
}

int pvr_target_valid(const PvrTarget *t)
{
    u32 bpp = pixel_bytes(t->ctrl & 7u);
    return (t->sof & PVR_FB_TEXTURE) && bpp && t->x0 <= t->x1 && t->y0 <= t->y1 &&
           t->x1 < 2048u && t->y1 < 1024u && t->pitch >= (t->x1 + 1u) * bpp && t->pitch <= 8192u;
}

static u32 packed(u32 ctrl, const u8 *c)
{
    u32 r = c[0], g = c[1], b = c[2], a = c[3], k = (ctrl >> 8) & 255u;
    switch (ctrl & 7u) {
    case 0: /* KRGB0555 */
    case 3: /* ARGB1555 */
        a = (ctrl & 7u) ? (u32)(a >= ((ctrl >> 16) & 255u)) : k >> 7;
        return (a << 15) | ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
    case 1: return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
    case 2: return ((a >> 4) << 12) | ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4);
    case 5: a = k; break; /* KRGB0888 */
    default: break; /* RGB888 or ARGB8888 */
    }
    return (a << 24) | (r << 16) | (g << 8) | b;
}

/* The staging row pitch is independent of the guest's. A clipped surface still starts
 * at (0,0), and the selector is never part of a texture address. */
int pvr_target_store(const PvrTarget *t, const u8 *rgba, u32 row_pitch)
{
    u32 bpp = pixel_bytes(t->ctrl & 7u), mask = PVRX_VRAM_SIZE - 1u;
    if (!rgba || !pvr_target_valid(t) || row_pitch < (t->x1 + 1u) * 4u) return 0;
    u8 *vram = pvr_vram();
    u32 begin = (t->sof + t->y0 * t->pitch + t->x0 * bpp) & mask;
    u32 span = (t->y1 - t->y0) * t->pitch + (t->x1 + 1u - t->x0) * bpp;
    for (u32 y = t->y0; y <= t->y1; y++) {
        const u8 *src = rgba + y * row_pitch + t->x0 * 4u;
        u32 at = t->sof + y * t->pitch + t->x0 * bpp;
        for (u32 x = t->x0; x <= t->x1; x++, src += 4, at += bpp) {
            u32 value = packed(t->ctrl, src);
            for (u32 i = 0; i < bpp; i++) vram[(at + i) & mask] = (u8)(value >> (8u * i));
        }
    }
    u32 first = span < PVRX_VRAM_SIZE - begin ? span : PVRX_VRAM_SIZE - begin;
    pvr_vram_written(begin, first);
    if (first < span) pvr_vram_written(0, span - first);
    return 1;
}
