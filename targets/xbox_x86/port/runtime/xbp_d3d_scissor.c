/* D3DDevice_SetScissors on Direct3D 11 (xbp_d3d.h): the guest's rectangles (D3DRECT x1 y1 x2 y2, in the render
 * target's pixels; Count 0 turns scissoring off) become host scissor bands. Direct3D 11 takes one scissor rectangle per
 * viewport, so a draw under several rectangles, or under Exclusive (draw outside the rectangles), is drawn once per
 * band: the target is cut into a grid along every rectangle edge, the cells wanted are kept, and the cells of a grid
 * row that touch are joined into one band. Bands never overlap, so a blended draw is not applied twice.
 *
 * Nearest existing: xbp_d3d_view.h (the viewport, one rectangle the draw is mapped into) - a scissor clips without
 * mapping, may be many rectangles or their complement, and needs the draw repeated per band. */
#include <windows.h>
#include "xbp_d3d.h"
#include "present.h"

#define MAX_BANDS 64u

u32 g_xbp_scissor_bands; /* bands of the last scissored draw, for --dump-passes */

static void add_edge(s32 *edges, u32 *n, s32 v)
{
    u32 i = *n;
    for (u32 k = 0; k < *n; k++)
        if (edges[k] == v) return;
    while (i > 0 && edges[i - 1] > v) {
        edges[i] = edges[i - 1];
        i--;
    }
    edges[i] = v;
    (*n)++;
}

static s32 clamp_to(s32 v, s32 hi) { return v < 0 ? 0 : v > hi ? hi : v; }

/* The guest's rectangles, clipped to the w x h target, as bands; returns their number */
u32 xbp_scissor_bands(s32 out[][4], u32 cap, u32 w, u32 h)
{
    s32 rect[8][4], xs[18], ys[18];
    u32 nx = 0, ny = 0, nr = 0, n = 0, count = g_xd.scissor_count < 8u ? g_xd.scissor_count : 8u;
    add_edge(xs, &nx, 0), add_edge(xs, &nx, (s32)w), add_edge(ys, &ny, 0), add_edge(ys, &ny, (s32)h);
    for (u32 i = 0; i < count; i++) {
        const s32 *g = g_xd.scissor_rects[i];
        s32 x1 = clamp_to(g[0], (s32)w), y1 = clamp_to(g[1], (s32)h), x2 = clamp_to(g[2], (s32)w), y2 = clamp_to(g[3], (s32)h);
        if (x1 >= x2 || y1 >= y2) continue;
        rect[nr][0] = x1, rect[nr][1] = y1, rect[nr][2] = x2, rect[nr][3] = y2, nr++;
        add_edge(xs, &nx, x1), add_edge(xs, &nx, x2), add_edge(ys, &ny, y1), add_edge(ys, &ny, y2);
    }
    for (u32 j = 0; j + 1u < ny; j++) {
        s32 start = -1;
        for (u32 k = 0; k + 1u <= nx; k++) {
            int want = 0;
            if (k + 1u < nx) {
                int covered = 0;
                for (u32 i = 0; i < nr && !covered; i++)
                    covered = rect[i][0] <= xs[k] && xs[k + 1u] <= rect[i][2] && rect[i][1] <= ys[j] && ys[j + 1u] <= rect[i][3];
                want = g_xd.scissor_exclusive ? !covered : covered;
            }
            if (want && start < 0) start = xs[k];
            if (!want && start >= 0) {
                if (n < cap) out[n][0] = start, out[n][1] = ys[j], out[n][2] = xs[k], out[n][3] = ys[j + 1u], n++;
                start = -1;
            }
        }
    }
    return n;
}

/* The draw, under the guest's scissors when it set any. sx, sy: host target pixels per guest pixel. */
void xbp_scissor_draw(void *ctx, u32 indices, u32 first, float sx, float sy)
{
    ID3D11DeviceContext *c = (ID3D11DeviceContext *)ctx;
    s32 band[MAX_BANDS][4];
    u32 w, h, n;
    if (!g_xd.scissor_count) {
        ID3D11DeviceContext_DrawIndexed(c, indices, first, 0);
        return;
    }
    xbp_target_size(&w, &h);
    n = xbp_scissor_bands(band, MAX_BANDS, w, h);
    g_xbp_scissor_bands = n;
    for (u32 i = 0; i < n; i++) {
        D3D11_RECT r;
        r.left = (LONG)((f32x)band[i][0] * sx), r.top = (LONG)((f32x)band[i][1] * sy);
        r.right = (LONG)((f32x)band[i][2] * sx + 0.5f), r.bottom = (LONG)((f32x)band[i][3] * sy + 0.5f);
        ID3D11DeviceContext_RSSetScissorRects(c, 1, &r);
        ID3D11DeviceContext_DrawIndexed(c, indices, first, 0);
    }
}
