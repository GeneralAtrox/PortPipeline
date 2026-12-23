/* The N64 renderer's part of the widescreen check (base/wide_check.h): each draw rdp_draw is about to make, with its
 * screen box, scissor and state, and each perspective object for the cull statistic. Called only with --wide-check.
 * A draw is rdp_draw's batch (one DrawIndexed: the number the frame capture's "draw" records count); inside it, a run
 * of triangles with the same combiner, colours and texture is one primitive, reported with the batch's number.
 * Nearest existing: n64_rdp_d3d11.c radar_batch (groups a batch's perspective triangles by guest vertex address). */
#include "n64_gbi.h"
#include "wide_check.h"

static int same_state(const Vertex *a, const Vertex *b)
{
    return a->cc0 == b->cc0 && a->cc1 == b->cc1 && a->prim == b->prim && a->env == b->env && a->base == b->base &&
           a->mode == b->mode && a->w == b->w && a->h == b->h;
}

static const char *what(const Vertex *v, int flat)
{
    if (v->mode == 64) return "fill";
    if ((v->mode & 12) == 8) return "copy";
    if (v->mode & RECT_FILTER) return "texrect";
    return flat ? "2d" : "3d";
}

/* One primitive: triangles i..j of batch n under scissor s. */
static void primitive(const Frame *f, u32 n, u32 i, u32 j, const Scissor *s)
{
    f32 x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    int flat = 1, any = 0;
    char detail[96];
    for (u32 k = i; k < j; k++) {
        const Vertex *v = &f->v[k];
        if (v->p[3] != 1.0f || f->source[k]) flat = 0;
        if (v->p[3] <= 0.0f) continue;
        f32 x = v->p[0] / v->p[3], y = v->p[1] / v->p[3];
        x0 = fminf(x0, x), x1 = fmaxf(x1, x), y0 = fminf(y0, y), y1 = fmaxf(y1, y);
        any = 1;
    }
    if (!any) return;
    const Vertex *v = &f->v[i];
    u32 key[7] = {v->cc0, v->cc1, v->mode & 0xffffu, v->w, v->h, (u32)flat, f->source[i]};
    WideDraw d = {0};
    d.index = n;
    d.id = wide_check_hash(key, flat ? sizeof key - sizeof key[6] : sizeof key, 0x6e3634ull);
    d.x0 = x0, d.y0 = y0, d.x1 = x1, d.y1 = y1;
    d.sx0 = 2.0f * s->left - 1.0f, d.sx1 = 2.0f * s->right - 1.0f;
    d.sy0 = 1.0f - 2.0f * s->bottom, d.sy1 = 1.0f - 2.0f * s->top;
    d.flat = flat;
    d.blend = (v->mode & 16) != 0;
    d.colour = v->prim;
    d.tex_w = v->base ? v->w : 0, d.tex_h = v->base ? v->h : 0;
    d.what = what(v, flat);
    snprintf(detail, sizeof detail, "tris=%u-%u cc=%08x:%08x env=%08x shade=%08x mode=%x src=%08x", i / 3, j / 3,
             v->cc0, v->cc1, v->env, v->color, v->mode, f->source[i]);
    d.detail = detail;
    wide_check_draw(&d);
}

/* The cull statistic's objects: a batch's perspective triangles split as radar_batch splits them (texture, or a jump
 * outside a 512-byte guest vertex neighbourhood), keyed by the run's first guest vertex address. */
static void objects(const Frame *f, u32 i, u32 end)
{
    while (i < end) {
        u32 key = f->source[i], j = i + 3;
        if (!key) { i = j; continue; }
        while (j < end && f->source[j] && f->v[j].base == f->v[i].base && f->source[j] + 512 > key &&
               f->source[j] < key + 512)
            j += 3;
        f32 x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (u32 k = i; k < j; k++) {
            const f32 *p = f->v[k].p;
            if (p[3] <= 0.0f) continue;
            x0 = fminf(x0, p[0] / p[3]), x1 = fmaxf(x1, p[0] / p[3]);
            y0 = fminf(y0, p[1] / p[3]), y1 = fmaxf(y1, p[1] / p[3]);
        }
        if (x1 >= x0) wide_check_object(key, x0, y0, x1, y1, 0.0f, 0.0f, 0u);
        i = j;
    }
}

void n64_wide_check(const Frame *f)
{
    u32 n = 0;
    for (u32 i = 0, j; i < f->count; i = j, n++) {
        u32 mode = f->v[i].mode & (19 | DEPTH_MASK | DEPTH_CLAMP);
        const Scissor *s = f->clip + i / 3;
        for (j = i + 3; j < f->count && (f->v[j].mode & (19 | DEPTH_MASK | DEPTH_CLAMP)) == mode &&
                        !memcmp(s, f->clip + j / 3, sizeof(*s));
             j += 3) {}
        if (mode & DEPTH_MASK) continue;
        for (u32 a = i, b; a < j; a = b) {
            for (b = a + 3; b < j && same_state(&f->v[a], &f->v[b]) && !f->source[a] == !f->source[b]; b += 3) {}
            primitive(f, n, a, b, s);
        }
        objects(f, i, j);
    }
}
