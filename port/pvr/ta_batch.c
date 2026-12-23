/* Turns the TA's polygons into batches of triangles.
 *
 * A strip's triangle k is vertices k, k+1, k+2; odd triangles swap their first two so that every triangle of a strip
 * has the first one's winding, as the PowerVR sees them. The ISP word's culling mode then drops triangles by the
 * sign of their screen-space area (y down: positive is clockwise on screen): mode 2 culls counter-clockwise, mode 3
 * clockwise. Flat-shaded polygons (no Gouraud bit) take the colours of each triangle's last vertex.
 * A wider or taller frame (port_widescreen, port_tallscreen): an untextured triangle that covers exactly the 640x480 screen (a fade, a dimmed
 * backdrop) is widened to the frame, and so are the bars of a letterbox over a world (tb_letterbox); everything else
 * keeps its screen place, so 2D art stays 4:3. A scene with no triangle past the screen but a flat fill (a menu: 2D art
 * only, with its fade) is noted, so the frame around its screen is the border colour rather than the background
 * plane's, which the art hid on the console. If nothing reaches the screen's edges either (a logo on a plain
 * background) the background plane is what the console showed there, and it goes on to the frame's edges. */
#include <stdlib.h>
#include <string.h>
#include "pvr_int.h"
#include "platform.h"

extern const int dc_snap_ui;
const int dc_snap_ui_default = 0;
#pragma comment(linker, "/alternatename:_dc_snap_ui=_dc_snap_ui_default")

#define ISP_CULL_SHIFT 27
#define ISP_GOURAUD (1u << 23)
#define CULL_CCW 2u
#define CULL_CW 3u
#define UV_SLOP 0.0001f /* a sprite's derived fourth corner lands a rounding error outside */

void tb_reset(PvrScene *s)
{
    s->nvtx = 0;
    s->nbatch = 0;
    s->passes = 0;
    s->max_z = 0.0f;
    s->beyond = s->touch = 0;
    s->strip_n = 0;
    s->open = 0;
    memset(s->range, 0, sizeof s->range);
}

static void *grow(void *p, u32 *cap, u32 need, u32 size)
{
    u32 n = *cap ? *cap : 4096u;
    void *q;
    while (n < need) n *= 2u;
    if (n == *cap) return p;
    q = realloc(p, (size_t)n * size);
    if (!q) port_exit("pvr: out of memory for the scene", 4);
    *cap = n;
    return q;
}

void tb_poly(PvrScene *s, u32 list, u32 isp, u32 tsp, u32 tcw, u32 flags, const u16 clip[4])
{
    PvrBatch *b = s->nbatch ? &s->batch[s->nbatch - 1u] : NULL;
    s->strip_n = 0;
    if (s->open && b && b->list == list && b->isp == isp && b->tsp == tsp && b->tcw == tcw && b->flags == flags &&
        !memcmp(b->clip, clip, sizeof b->clip))
        return;
    s->batch = grow(s->batch, &s->bcap, s->nbatch + 1u, sizeof *s->batch);
    b = &s->batch[s->nbatch++];
    b->list = list;
    b->first = s->nvtx;
    b->count = 0;
    b->isp = isp;
    b->tsp = tsp;
    b->tcw = tcw;
    b->flags = flags;
    b->uv_out = 0;
    memmove(b->clip, clip, sizeof b->clip);
    s->open = 1;
}

static int finite_depth(f32 z) { return z > 0.0f && z < 3.0e38f; }

/* A full-screen triangle that is a fill, not art, covers a wider or taller frame: untextured (a fade), or textured
 * with the smallest texture, 8x8, which holds no picture at 640x480 (Power Stone 2's white EIDOS screen). */
static f32 off(f32 a, f32 b) { return a < b ? b - a : a - b; }
/* One depth, give or take the rounding of a projected flat picture's corners. */
static int is_flat(const PvrVtx *o)
{
    return off(o[0].z, o[1].z) <= o[0].z * 1e-4f && off(o[0].z, o[2].z) <= o[0].z * 1e-4f;
}
static int is_fill(u32 flags, u32 tsp) { return !(flags & PVR_BF_TEXTURE) || !(tsp & 0x3fu); }

static void widen_full_screen(PvrVtx *o, u32 flags, u32 tsp)
{
    f32 k = port_widescreen(), ky = port_tallscreen(), x0 = o[0].x, x1 = o[0].x, y0 = o[0].y, y1 = o[0].y;
    if ((k <= 1.0f && ky <= 1.0f) || !is_fill(flags, tsp)) return;
    for (u32 i = 1; i < 3u; i++) {
        x0 = o[i].x < x0 ? o[i].x : x0;
        x1 = o[i].x > x1 ? o[i].x : x1;
        y0 = o[i].y < y0 ? o[i].y : y0;
        y1 = o[i].y > y1 ? o[i].y : y1;
    }
    if (x0 < -1.0f || x0 > 0.5f || x1 < 639.0f || x1 > 641.0f || y0 > 0.5f || y1 < 479.0f) return;
    for (u32 i = 0; i < 3u; i++) {
        if (dc_snap_ui && !(flags & PVR_BF_TEXTURE)) {
            if (o[i].x == 639.0f) o[i].x = 640.0f;
            if (o[i].y == 479.0f) o[i].y = 480.0f;
        }
        o[i].x = 320.0f + (o[i].x - 320.0f) * k;
        o[i].y = 240.0f + (o[i].y - 240.0f) * ky;
    }
}

/* A triangle past the screen's edge by more than the overscan a menu's art may reach into (Power Stone 2's reach 4
 * pixels; its 3D scenes 17 and more). */
#define OVERSCAN 8.0f
static int past_screen(const PvrVtx *o)
{
    int past = 0;
    for (u32 i = 0; i < 3u; i++) {
        if (o[i].x < -OVERSCAN || o[i].x > 640.0f + OVERSCAN) past |= PVR_TOUCH_SIDES;
        if (o[i].y < -OVERSCAN || o[i].y > 480.0f + OVERSCAN) past |= PVR_TOUCH_ENDS;
    }
    return past;
}

/* The screen's edges a triangle reaches: PVR_TOUCH_SIDES, PVR_TOUCH_ENDS (top or bottom); and PVR_ART_LEFT, _RIGHT if
 * it is flat and one of its sides runs down that whole edge (a menu's backdrop, or half of one). */
static int touches(const PvrVtx *o)
{
    int t = 0, flat = is_flat(o);
    for (u32 i = 0; i < 3u; i++) {
        const PvrVtx *n = &o[i == 2u ? 0u : i + 1u];
        if (flat && off(o[i].x, n->x) <= 0.01f && off(o[i].y, n->y) >= 479.0f) {
            if (o[i].x >= -OVERSCAN && o[i].x <= 0.5f) t |= PVR_ART_LEFT;
            if (o[i].x >= 639.5f && o[i].x <= 640.0f + OVERSCAN) t |= PVR_ART_RIGHT;
        }
        if (o[i].x <= 0.5f || o[i].x >= 639.5f) t |= PVR_TOUCH_SIDES;
        if (o[i].y <= 0.5f || o[i].y >= 479.5f) t |= PVR_TOUCH_ENDS;
    }
    return t;
}

/* Also with something past the top or bottom only (a title dropping in), if a picture ends at both sides. */
int tb_framed(const PvrScene *s)
{
    int art = (s->touch & (PVR_ART_LEFT | PVR_ART_RIGHT)) == (PVR_ART_LEFT | PVR_ART_RIGHT) && !(s->beyond & PVR_TOUCH_SIDES);
    return (port_widescreen() > 1.0f && (art || (!s->beyond && (s->touch & PVR_TOUCH_SIDES)))) ||
           (port_tallscreen() > 1.0f && !s->beyond && (s->touch & PVR_TOUCH_ENDS));
}

/* A letterbox over a world the wider frame shows more of: its bars are flat fills as wide as the screen, or a little
 * wider (Power Stone 2's opening: -11 to 651), that reach the screen's top or bottom. They grow about the screen's
 * centre as a full-screen fill does. Only once the scene is parsed: over 2D art (nothing beyond) a bar stays with it. */
#define BAR_OVER 16.0f
void tb_letterbox(PvrScene *s)
{
    f32 k = port_widescreen(), ky = port_tallscreen();
    if (!s->beyond || (k <= 1.0f && ky <= 1.0f)) return;
    for (u32 b = 0; b < s->nbatch; b++) {
        const PvrBatch *bt = &s->batch[b];
        if (!is_fill(bt->flags, bt->tsp) || bt->list == PVRX_LIST_OPAQUE_MOD || bt->list == PVRX_LIST_TRANS_MOD) continue;
        for (PvrVtx *o = s->vtx + bt->first, *end = o + bt->count; o + 2 < end; o += 3) {
            f32 x0 = o[0].x, x1 = o[0].x, y0 = o[0].y, y1 = o[0].y;
            int square = is_flat(o);
            for (u32 i = 1; i < 3u; i++) {
                x0 = o[i].x < x0 ? o[i].x : x0, x1 = o[i].x > x1 ? o[i].x : x1;
                y0 = o[i].y < y0 ? o[i].y : y0, y1 = o[i].y > y1 ? o[i].y : y1;
            }
            for (u32 i = 0; i < 3u; i++) square &= (o[i].x == x0 || o[i].x == x1) && (o[i].y == y0 || o[i].y == y1);
            if (!square || x0 > 0.5f || x0 < -BAR_OVER || x1 < 639.0f || x1 > 640.0f + BAR_OVER || (y0 > 0.5f && y1 < 479.0f))
                continue;
            for (u32 i = 0; i < 3u; i++) {
                o[i].x = 320.0f + (o[i].x - 320.0f) * k;
                if (o[i].y <= 0.5f || o[i].y >= 479.0f) o[i].y = 240.0f + (o[i].y - 240.0f) * ky;
            }
        }
    }
}

/* For pvr_game_wide: `more` further vertices at the end of batch b, for the caller to fill; returns the batch's first.
 * The vertices after it move up, so pointers into s->vtx are stale. */
PvrVtx *tb_extend(PvrScene *s, u32 b, u32 more)
{
    u32 end = s->batch[b].first + s->batch[b].count, after = s->nvtx - end;
    s->vtx = grow(s->vtx, &s->vcap, s->nvtx + more, sizeof *s->vtx);
    memmove(s->vtx + end + more, s->vtx + end, (size_t)after * sizeof *s->vtx);
    memset(s->vtx + end, 0, (size_t)more * sizeof *s->vtx);
    if (s->seq) {
        s->seq = grow(s->seq, &s->seq_cap, s->nvtx + more, sizeof *s->seq);
        memmove(s->seq + end + more, s->seq + end, (size_t)after * sizeof *s->seq);
        memset(s->seq + end, 0, (size_t)more * sizeof *s->seq); /* no guest vertex: still between ticks */
    }
    for (u32 i = 0; i < s->nbatch; i++)
        if (i != b && s->batch[i].first >= end) s->batch[i].first += more;
    for (u32 i = 0; i < more; i++) s->vtx[end + i].batch = b;
    s->batch[b].count += more;
    s->nvtx += more;
    return s->vtx + s->batch[b].first;
}

/* Some engines bias the far edge of every 2D tile inward by a fraction
 * of a pixel. On the original grid both edges cover the same samples.
 * Reconstruct that coverage before scaling, also collapsing zero-width
 * space glyphs. Leave projected meshes and the stock resolution alone. */
static f32 sample_edge(f32 x)
{
    if (!(x > -32768.0f && x < 32768.0f)) return x;
    s32 i = (s32)x;
    return (f32)(i + (x - (f32)i >= 0.5f) - (x - (f32)i < -0.5f));
}

static void snap_tile(PvrVtx *o, u32 flags)
{
    if (!dc_snap_ui || g_gfx.draw_h <= 480u || !(flags & PVR_BF_TEXTURE)) return;
    if (o[0].z != o[1].z || o[0].z != o[2].z) return;
    if (o[0].x != o[1].x && o[0].x != o[2].x && o[1].x != o[2].x) return;
    if (o[0].y != o[1].y && o[0].y != o[2].y && o[1].y != o[2].y) return;
    for (u32 i = 0; i < 3u; i++) {
        o[i].x = sample_edge(o[i].x);
        o[i].y = sample_edge(o[i].y);
    }
}

static void emit(PvrScene *s, const PvrVtx *a, const PvrVtx *b, const PvrVtx *c)
{
    PvrBatch *bt = &s->batch[s->nbatch - 1u];
    u32 cull = (bt->isp >> ISP_CULL_SHIFT) & 3u;
    f32 area = (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x);
    PvrVtx *o;
    if (g_pvr_debug & PVR_DBG_NOCULL) cull = 0;
    if ((cull == CULL_CCW && area < 0.0f) || (cull == CULL_CW && area > 0.0f)) return;
    if (!finite_depth(a->z) || !finite_depth(b->z) || !finite_depth(c->z)) {
        /* The shader reconstructs clip w from reciprocal depth. If all
         * three w values are negative, no point can enter the clip volume.
         * Keep reporting crossings, zero and invalid depths separately. */
        if (finite_depth(-a->z) && finite_depth(-b->z) && finite_depth(-c->z)) {
            static int noted;
            if (!noted) port_log("pvr: culled triangle wholly behind the eye (list %u)\n", bt->list);
            noted = 1;
            return;
        }
        pvr_todo("pvr: a vertex with 1/w <= 0 or not finite (list %u)", bt->list);
        return;
    }
    s->vtx = grow(s->vtx, &s->vcap, s->nvtx + 3u, sizeof *s->vtx);
    o = &s->vtx[s->nvtx];
    o[0] = *a;
    o[1] = *b;
    o[2] = *c;
    if (g_parts_blend) { /* --interp-parts: the polygon vertex each came from (ta_parse.c vertex), 0 for sprites */
        s->seq = grow(s->seq, &s->seq_cap, s->nvtx + 3u, sizeof *s->seq);
        for (u32 i = 0; i < 3u; i++) s->seq[s->nvtx + i] = o[i].batch;
    }
    if (!(bt->isp & ISP_GOURAUD)) {
        o[0].base = o[1].base = c->base;
        o[0].offset = o[1].offset = c->offset;
    }
    if (!(is_fill(bt->flags, bt->tsp) && is_flat(o))) { /* a flat fill (a fade) is neither */
        if (s->beyond != (PVR_TOUCH_SIDES | PVR_TOUCH_ENDS)) s->beyond |= past_screen(o);
        if (!(s->beyond & PVR_TOUCH_SIDES)) s->touch |= touches(o); /* past the sides: a world, never framed */
    }
    snap_tile(o, bt->flags);
    widen_full_screen(o, bt->flags, bt->tsp);
    for (u32 i = 0; i < 3u; i++) {
        o[i].batch = s->nbatch - 1u;
        if (o[i].z > PVR_DEPTH_TOP) o[i].z = PVR_DEPTH_TOP; /* a GPU's interpolation overflows at w = 1/z near FLT_MIN */
        if (o[i].u < -UV_SLOP || o[i].u > 1.0f + UV_SLOP) bt->uv_out |= PVR_UVO_U;
        if (o[i].v < -UV_SLOP || o[i].v > 1.0f + UV_SLOP) bt->uv_out |= PVR_UVO_V;
        if (o[i].z > s->max_z) s->max_z = o[i].z;
    }
    s->nvtx += 3u;
    bt->count += 3u;
}

/* A scrolling panorama drawn as two consecutive copies of a screen-wide
 * strip. Reuse the outer tile on each exposed side without changing UVs,
 * central projection or how much of the world the guest simulates. */
static void extend_panorama(PvrScene *s)
{
    const PvrBatch *b = &s->batch[s->nbatch - 1u];
    if (!dc_snap_ui || b->count != 12u || b->list != PVRX_LIST_OPAQUE ||
        !(b->flags & PVR_BF_TEXTURE) || port_widescreen() <= 1.0f) return;
    PvrVtx quad[6];
    const PvrVtx *v = s->vtx + b->first;
    f32 left = v[0].x, mid = v[1].x, right = v[7].x;
    if (!(left >= -641.0f && left <= 1.0f) || mid != v[6].x || mid - left < 639.99f || mid - left > 640.01f ||
        right - mid < 639.99f || right - mid > 640.01f || v[2].y - v[0].y < 100.0f) return;
    for (u32 i = 0; i < 6; i++) {
        if (v[i].z != v[0].z || v[i+6].z != v[0].z || v[i].y != v[i+6].y ||
            v[i].u != v[i+6].u || v[i].v != v[i+6].v) return;
    }
    memcpy(quad, v, sizeof quad);
    f32 reach = 320.0f * (port_widescreen() - 1.0f);
    for (int side = -1; side <= 1; side += 2) {
        f32 edge = side < 0 ? left : right;
        if (side < 0 ? edge > -reach : edge < 640.0f + reach) {
            PvrVtx copy[6];
            f32 start = side < 0 ? edge - 640.0f : edge;
            for (u32 i = 0; i < 6; i++) {
                copy[i] = quad[i];
                copy[i].x = quad[i].x == left ? start : start + 640.0f;
            }
            emit(s, copy, copy + 1, copy + 2);
            emit(s, copy + 3, copy + 4, copy + 5);
        }
    }
}

void tb_vertex(PvrScene *s, const PvrVtx *v, int end_of_strip)
{
    if (!s->open) return;
    if (s->strip_n >= 2u) {
        if (s->strip_n & 1u)
            emit(s, &s->strip[1], &s->strip[0], v);
        else
            emit(s, &s->strip[0], &s->strip[1], v);
    }
    s->strip[0] = s->strip[1];
    s->strip[1] = *v;
    s->strip_n++;
    if (end_of_strip) {
        if (dc_snap_ui && s->strip_n == 4u) extend_panorama(s);
        s->strip_n = 0;
    }
}

void tb_quad(PvrScene *s, const PvrVtx v[4])
{
    if (!s->open) return;
    emit(s, &v[0], &v[1], &v[2]);
    emit(s, &v[0], &v[2], &v[3]);
    s->strip_n = 0;
}

void tb_tri(PvrScene *s, const PvrVtx v[3])
{
    if (!s->open) return;
    emit(s, &v[0], &v[1], &v[2]);
    s->strip_n = 0;
}
