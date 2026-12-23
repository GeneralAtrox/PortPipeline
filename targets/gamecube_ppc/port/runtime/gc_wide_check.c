/* The GameCube's part of the widescreen check's cull data (base/wide_check.h, report-only): each perspective draw gx_draw
 * makes while the wide picture is being drawn (gx_display_rt, the Hor+ display copy), with its box in the wide frame.
 * The game draws its 4:3 EFB; gx_xf_display places the same clip-space vertices in the wide picture, so the box is
 * taken from its output. A draw is one GX primitive, known by its look: its four texture images, TEV order and vertex
 * format. Orthographic draws (XF 0x1026) are 2D and left out. Called only with --wide-check. Nearest existing:
 * gc_gx_fcap.c gx_radar (projects a draw's vertices for the scene dump's radar). */
#include <stdlib.h>
#include "base.h"
#include "gc_gx_display.h"
#include "wide_check.h"

void gc_wide_check(const GxVtx *v, u32 n, u32 vat)
{
    u32 key[13];
    f32 x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, z0 = 1e30f, z1 = -1e30f;
    GxVtx *d;
    if (g_gx.xf[0x1026] || !n || (d = (GxVtx *)malloc(n * sizeof *d)) == NULL) return;
    gx_xf_display(d, v, n);
    for (u32 i = 0; i < n; i++) {
        f32 q = d[i].pos[3];
        if (q <= 0.0f) continue;
        f32 x = d[i].pos[0] / q, y = d[i].pos[1] / q;
        x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
        z0 = q < z0 ? q : z0, z1 = q > z1 ? q : z1;
    }
    free(d);
    if (x1 < x0) return;
    for (u32 t = 0; t < 4u; t++) key[t] = g_gx.bp[0x94u + t];
    for (u32 t = 0; t < 8u; t++) key[4u + t] = g_gx.bp[0x28u + t];
    key[12] = vat;
    wide_check_object(wide_check_hash(key, sizeof key, 0x6763ull), x0, y0, x1, y1, z0, z1, n);
}
