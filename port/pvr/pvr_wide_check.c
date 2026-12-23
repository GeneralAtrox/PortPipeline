/* The Dreamcast renderer's part of the widescreen check (base/wide_check.h): each batch draw_list is about to draw,
 * with its vertices' box and the scissor really applied, and its textured perspective batches for the cull statistic.
 * Called only with --wide-check. A batch's vertices are the TA's, in 640x480 screen pixels with 1/w as z; the screen
 * is the frame's 4:3 middle, so a vertex at x lands at (x / 320 - 1) / wide_k across the frame. A batch whose vertices
 * all share one 1/w is flat (a sprite, a 2D panel, a full-screen fade). The draw's number is its batch index, the one
 * the frame capture's records give. Nearest existing: pvr_draw.c radar_batch (projects a batch's vertices for the
 * scene dump's radar). */
#include "pvr_int.h"
#include "present.h"
#include "wide_check.h"

void pvr_wide_check(const PvrScene *s, const PvrBatch *b, u32 index)
{
    f32 wk = port_widescreen(), tk = port_tallscreen(), x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, z = 0, z0 = 1e30f, z1 = -1e30f;
    int flat = 1;
    char detail[96];
    if (!b->count) return;
    for (u32 i = b->first; i < b->first + b->count; i++) {
        const PvrVtx *v = &s->vtx[i];
        f32 x = (v->x / 320.0f - 1.0f) / wk, y = (1.0f - v->y / 240.0f) / tk;
        z0 = v->z < z0 ? v->z : z0, z1 = v->z > z1 ? v->z : z1;
        if (i == b->first) z = v->z;
        else if (v->z != z) flat = 0;
        x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
    }
    u32 key[4] = {b->list, b->tsp, b->tcw, b->isp};
    WideDraw d = {0};
    d.index = index;
    d.id = wide_check_hash(key, sizeof key, 0x707672ull);
    d.x0 = x0, d.y0 = y0, d.x1 = x1, d.y1 = y1;
    wide_check_d3d_scissor(&d.sx0);
    d.flat = flat;
    d.blend = b->list == 2u || b->list == 4u; /* translucent and punch-through lists */
    d.tex_w = b->flags & PVR_BF_TEXTURE ? 8u << (b->tsp >> 3 & 7u) : 0;
    d.tex_h = b->flags & PVR_BF_TEXTURE ? 8u << (b->tsp & 7u) : 0;
    d.what = b->list == 0u ? "opaque" : b->list == 2u ? "translucent" : b->list == 4u ? "punch" : "list";
    snprintf(detail, sizeof detail, "list=%u isp=%08x tsp=%08x tcw=%08x verts=%u", b->list, b->isp, b->tsp, b->tcw,
             b->count);
    d.detail = detail;
    wide_check_draw(&d);
    if (!flat && (b->flags & PVR_BF_TEXTURE)) wide_check_object(d.id, x0, y0, x1, y1, z0, z1, b->count);
}
