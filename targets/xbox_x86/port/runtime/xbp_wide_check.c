/* The original Xbox's part of the widescreen check's cull data (base/wide_check.h, report-only): each perspective draw
 * xbp_gpu_draw makes into the full screen, after widen_projection, with its box in the wide frame. The vertices are clip
 * space with w (fixed function or the vertex program, run on the CPU), and widen_projection has scaled x by 1/ratio, so
 * the caller passes only draws whose guest viewport covers the whole screen (xbp_gpu_draw's `full`), so x/w and y/w are the frame's own coordinates. A draw is a batch of
 * triangles, known by its look: its four textures and its two shaders. Called only with --wide-check. Nearest existing:
 * xbp_fcap_draw (the frame capture's per-draw record). */
#include "xbp_d3d.h"
#include "wide_check.h"

void xbp_wide_check(const XbpHv *v, u32 n, f32 edge)
{
    u32 key[6];
    f32 x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, z0 = 1e30f, z1 = -1e30f;
    for (u32 i = 0; i < n; i++) {
        f32 q = v[i].p[3];
        if (q <= 0.0f) continue;
        f32 x = v[i].p[0] / q, y = v[i].p[1] / q;
        x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
        z0 = q < z0 ? q : z0, z1 = q > z1 ? q : z1;
    }
    if (x1 < x0) return;
    for (u32 t = 0; t < 4u; t++) key[t] = g_xd.tex[t];
    key[4] = g_xd.pshader, key[5] = g_xd.vshader;
    wide_check_set_edge(edge);
    wide_check_object(wide_check_hash(key, sizeof key, 0x78626full), x0, y0, x1, y1, z0, z1, n);
}
