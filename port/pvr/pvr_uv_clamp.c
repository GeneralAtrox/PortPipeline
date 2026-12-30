/* The texture coordinates a scene's 2D art may be sampled at in a frame drawn finer than the console's.
 *
 * One batch holds a whole line of text, so its limits cannot be the batch's: a glyph's neighbours on the sheet lie well
 * inside the box round all of them, and showed as slivers beside the digits of a race's lap times. Each picture has its own
 * (base/uv_clamp.h), and the batch goes to the pixel shader as a run of records, one per change of limits, in the order
 * its triangles were submitted, so autosort's ties fall as before. World geometry, minified mip chains, pack images and
 * coordinates that repeat keep the plain sampling. At the console's own resolution there is one record per batch, without
 * limits, and nothing of what is uploaded changes.
 * Nearest existing: pvr_states.c address - the same for a texture's own edge. */
#include <stdlib.h>
#include "pvr_pipeline.h"
#include "platform.h"
#include <float.h>
#include "uv_clamp.h"

#define TCW_MIPMAPPED (1u << 31)
#define TSP_BILINEAR (1u << 13)

static PvrUvRun *g_run;
static UvQuad *g_quad;
static u32 *g_quad_at; /* each quad's first vertex */
static u32 g_nrun, g_run_cap, g_quad_cap;

static void *grown(void *p, u32 *cap, u32 need, size_t size)
{
    u32 n = *cap ? *cap : 1024u;
    if (need <= *cap) return p;
    while (n < need) n *= 2u;
    if ((p = realloc(p, n * size)) == NULL) port_exit("pvr: out of memory for the scene", 4);
    *cap = n;
    return p;
}

/* The batch's next triangles, with these limits: they join the run before if that has the same. */
static void add(u32 batch, u32 first, u32 count, const f32 lim[4])
{
    PvrUvRun *r = g_nrun ? &g_run[g_nrun - 1u] : NULL;
    if (r && r->batch == batch && !memcmp(r->lim, lim, sizeof r->lim)) {
        r->count += count;
        return;
    }
    g_run = grown(g_run, &g_run_cap, g_nrun + 1u, sizeof *g_run);
    r = &g_run[g_nrun++];
    r->batch = batch;
    r->first = first;
    r->count = count;
    memcpy(r->lim, lim, sizeof r->lim);
}

/* How far a texture coordinate moves over half a console pixel, in either direction; at most half a texel. c: its value
 * at the triangle's corners. *reach keeps the least of the batch's triangles. */
static void half_pixel(const PvrVtx v[3], const f32 c[3], f32 area, f32 texel, f32 *reach)
{
    f32 across = (c[1] - c[0]) * (v[2].y - v[0].y) - (c[2] - c[0]) * (v[1].y - v[0].y);
    f32 down = (c[2] - c[0]) * (v[1].x - v[0].x) - (c[1] - c[0]) * (v[2].x - v[0].x);
    f32 half = 0.5f * (fabsf(across) + fabsf(down)) / fabsf(area);
    half = half < 0.5f * texel ? half : 0.5f * texel;
    *reach = half < *reach ? half : *reach;
}

/* The box round all of a flat batch's coordinates, for the triangles that are no picture of their own (a turned sprite, a
 * full texture): sampled no nearer its edge than the console's own pixel centres. A 640x480 movie in a 1024x512 texture
 * showed whatever followed it in texture memory along its last row and column. 0: the batch is not flat to the screen. */
static int batch_limits(const PvrScene *s, const PvrBatch *b, const f32 size[2], f32 lim[4])
{
    const PvrVtx *v = s->vtx + b->first;
    f32 low[2] = {FLT_MAX, FLT_MAX}, high[2] = {-FLT_MAX, -FLT_MAX}, reach[2] = {1.0f, 1.0f};
    for (u32 i = 0; i + 2u < b->count; i += 3u, v += 3) {
        f32 area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
        if (v[1].z != v[0].z || v[2].z != v[0].z) return 0;
        if (area == 0.0f) continue;
        for (u32 axis = 0; axis < 2u; axis++) {
            f32 c[3];
            for (u32 k = 0; k < 3u; k++) {
                c[k] = axis ? v[k].v : v[k].u;
                low[axis] = c[k] < low[axis] ? c[k] : low[axis];
                high[axis] = c[k] > high[axis] ? c[k] : high[axis];
            }
            half_pixel(v, c, area, 1.0f / size[axis], &reach[axis]);
        }
    }
    for (u32 axis = 0; axis < 2u; axis++) {
        if ((b->uv_out & (axis ? PVR_UVO_V : PVR_UVO_U)) || high[axis] - low[axis] < 2.0f * reach[axis]) continue;
        lim[axis] = low[axis] + reach[axis];
        lim[axis + 2u] = high[axis] - reach[axis];
    }
    return 1;
}

static int read_quad(const PvrVtx *v, const f32 size[2], int mip, UvQuad *q)
{
    f32 c[6][4];
    if (v[3].z != v[0].z) return 0;
    if (mip) {
        for (u32 i = 0; i < 6u; i++)
            if (v[i].z != v[0].z || !(v[i].u >= 0 && v[i].u <= 1 && v[i].v >= 0 && v[i].v <= 1)) return 0;
    }
    for (u32 i = 0; i < 6u; i++) c[i][0] = v[i].x, c[i][1] = v[i].y, c[i][2] = v[i].u, c[i][3] = v[i].v;
    return uv_quad_read(c, size, q);
}

/* The vertex shader maps 640x480 into the centre of the draw target. The sampler adds log2(D/4)
 * to LOD (zero D means no bias). Require actual magnification as well as negative biased LOD. */
static int magnified(const UvQuad *q, u32 tsp)
{
    f32 scale[2] = {g_gfx.draw_w / (640.0f * port_widescreen()), g_gfx.draw_h / (480.0f * port_tallscreen())};
    u32 d = (tsp >> 8) & 15u;
    f32 bias = d ? (f32)d / 4.0f : 1.0f;
    for (u32 t = 0; t < 2u; t++) {
        u32 axis = q->along[t];
        f32 pixels = (q->box[axis][1] - q->box[axis][0]) * scale[axis];
        f32 texels = fabsf(q->uv[t][1] - q->uv[t][0]);
        if (!(texels < pixels && texels * bias < pixels)) return 0;
    }
    return 1;
}

static void batch_runs(const PvrScene *s, u32 index, const f32 size[2], const f32 rest[4])
{
    const PvrBatch *b = &s->batch[index];
    int mip = (b->tcw & TCW_MIPMAPPED) != 0;
    u32 end = b->first + b->count, n = 0, cap = g_quad_cap, at = b->first;
    g_quad = grown(g_quad, &cap, b->count / 6u + 1u, sizeof *g_quad);
    g_quad_at = grown(g_quad_at, &g_quad_cap, b->count / 6u + 1u, sizeof *g_quad_at);
    for (u32 i = at; i + 6u <= end;) {
        if (read_quad(s->vtx + i, size, mip, &g_quad[n])) g_quad_at[n++] = i, i += 6u;
        else i += 3u;
    }
    uv_quads_join(g_quad, n);
    for (u32 k = 0; k < n; k++) {
        f32 lim[4];
        if (mip && !magnified(&g_quad[k], b->tsp)) continue;
        uv_quad_limits(&g_quad[k], size, lim);
        if (g_quad_at[k] > at) add(index, at, g_quad_at[k] - at, rest);
        add(index, g_quad_at[k], 6u, lim);
        at = g_quad_at[k] + 6u;
    }
    if (at < end || !b->count) add(index, at, end - at, rest);
}

const PvrUvRun *pvr_uv_runs(const PvrScene *s, ID3D11ShaderResourceView *const *srv, u32 *count)
{
    g_nrun = 0;
    for (u32 i = 0; i < s->nbatch; i++) {
        const PvrBatch *b = &s->batch[i];
        f32 lim[4] = {-FLT_MAX, -FLT_MAX, FLT_MAX, FLT_MAX};
        f32 size[2] = {(f32)(8u << (b->tsp >> 3 & 7u)), (f32)(8u << (b->tsp & 7u))};
        if (g_gfx.draw_w <= 640u || g_pvr_rtt || !srv[i] || !(b->tsp & TSP_BILINEAR) || pvr_tex_pack_mode(srv[i]))
            add(i, b->first, b->count, lim);
        else if (b->tcw & TCW_MIPMAPPED) {
            if (((b->tsp >> 13) & 3u) == 1u && g_gfx.aniso <= 1u) batch_runs(s, i, size, lim);
            else add(i, b->first, b->count, lim);
        } else if (!batch_limits(s, b, size, lim)) add(i, b->first, b->count, lim);
        else batch_runs(s, i, size, lim);
    }
    *count = g_nrun;
    return g_run;
}
