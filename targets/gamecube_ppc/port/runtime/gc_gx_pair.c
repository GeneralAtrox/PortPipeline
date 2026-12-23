/* Which triangle of the scene before each triangle is, and how far its vertices moved (gc_gx_interp.h).
 *
 * A GX draw is matched with one of the older scene's after the last match, within AHEAD, that has its signature
 * (length, view, modes, texture, tag): the nearest on the screen of the short ones, which repeat (particles, letters),
 * the first that is near enough otherwise (a long one up to FAR_AHEAD on: objects went out of view in between). Its triangles pair by index, if they could be the same a tick later: no
 * corner moved over GX_MOVE_MAX pixels, 1/w stayed within a factor of two and the sides kept their length.
 * Vertices at one place in the newer scene take one movement, the average of their paired triangles', so a mesh cannot
 * crack and a triangle with no pair moves with its neighbours.
 *
 * Nearness is measured in x/w, y/w and 1/w, as on the screen. The movement is kept in clip space: a point that goes
 * straight in the view goes straight there too, whatever its depth, and the GPU's own divide by the blended w gives the
 * right perspective. It also holds for a floor that passes behind the camera, where x/w means nothing.
 *
 * If most of the scene finds no pair, or the projection or the scene's size jumps, it is a cut and nothing is blended.
 *
 * Nearest existing: port/pvr/pvr_blend.c (the Dreamcast's, whose limits these are: its vertices come divided by w). */
#include <windows.h>
#include <xmmintrin.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "gc_gx_interp.h"

#ifndef GC_GPU_REPLAY
#define AHEAD 24u
#define FAR_AHEAD 512u          /* how far on a long draw is looked for, past a run of draws that are gone */
#define SHORT_DRAW 24u          /* vertices: every candidate is looked at */
#define SIDE_SLACK 4.0f         /* pixels a side may change in a tick, or this share of it */
#define SIDE_SHARE 0.35f
#define COLOUR_MAX 64           /* of 255: further is another colour, not a fade */
#define UV_SLIDE (1.0f / 64.0f) /* of a texture: further is another picture, not a scroll */
#define NEAR_W 0.001f
#define CUT_VERTICES 300u       /* a scene smaller than this is not judged by its size */
#define NO_PART 0xFFFFFFFFu

typedef struct Place { /* a place in the newer scene: its paired vertices' movements, added up */
    u32 key[4], scene, count;
    f32 d[4];
} Place;
static Place *s_place;
static u32 s_places, s_scene, *s_at, s_ats;

static f32 dist(f32 a, f32 b) { return a < b ? b - a : a - b; }
static f32 larger(f32 a, f32 b) { return a > b ? a : b; }

/* On the 640x480 screen, and 1/w; 0 at or behind the camera */
static int where(const f32 p[4], f32 s[3])
{
    if (!(p[3] > NEAR_W)) return 0;
    s[2] = 1.0f / p[3];
    s[0] = p[0] * s[2] * 320.0f, s[1] = p[1] * s[2] * 240.0f;
    return 1;
}

static f32 side(const f32 a[3], const f32 b[3])
{
    f32 dx = a[0] - b[0], dy = a[1] - b[1];
    return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(dx * dx + dy * dy)));
}

/* Part of it is behind the camera: measured as shares of its furthest corner's depth */
static int same_across(const GxVtx *o, const GxVtx *c, f32 *away)
{
    f32 deep = 0.0f;
    for (u32 i = 0; i < 3u; i++) deep = larger(deep, larger(fabsf(o[i].pos[3]), fabsf(c[i].pos[3])));
    for (u32 i = 0; i < 3u; i++) {
        f32 dx = dist(o[i].pos[0], c[i].pos[0]) * 320.0f, dy = dist(o[i].pos[1], c[i].pos[1]) * 240.0f;
        if (!(dx <= GX_MOVE_MAX * deep) || !(dy <= GX_MOVE_MAX * deep) || !(dist(o[i].pos[3], c[i].pos[3]) <= 0.5f * deep)) return 0;
        if (deep > 0.0f) *away += (dx + dy) / deep;
    }
    return 1;
}

/* Could c be the triangle o, a tick later? away: how far it moved, in pixels. The tests are written so that a
 * coordinate that is not a number fails them. */
static int same_triangle(const GxVtx *o, const GxVtx *c, f32 *away)
{
    f32 a[3][3], b[3][3];
    *away = 0.0f;
    for (u32 i = 0; i < 3u; i++)
        if (!where(o[i].pos, a[i]) || !where(c[i].pos, b[i])) return same_across(o, c, away);
    for (u32 i = 0; i < 3u; i++) {
        u32 k = (i + 1u) % 3u;
        f32 dx = dist(a[i][0], b[i][0]), dy = dist(a[i][1], b[i][1]), before = side(a[i], a[k]), now = side(b[i], b[k]);
        if (!(dx <= GX_MOVE_MAX) || !(dy <= GX_MOVE_MAX) || !(dist(a[i][2], b[i][2]) <= 0.5f * larger(a[i][2], b[i][2])) ||
            !(dist(before, now) <= larger(SIDE_SLACK, SIDE_SHARE * larger(before, now)))) return 0;
        *away += dx + dy;
    }
    return 1;
}

static u32 match(const GxScene *old, const GxScene *s, const GxPart *c, u32 from)
{
    u32 left = old->parts - from, reach = c->count > SHORT_DRAW ? FAR_AHEAD : AHEAD, end = from + (left < reach ? left : reach), best = NO_PART, first = NO_PART;
    f32 away = 0.0f, least = 0.0f;
    if (c->count < 3u) return NO_PART;
    for (u32 m = from; m < end; m++) {
        const GxPart *o = &old->part[m];
        if (!o->world || o->sig != c->sig || o->count != c->count) continue;
        if (first == NO_PART && m - from < AHEAD) first = m;
        if (!same_triangle(old->vtx + o->first, s->vtx + c->first, &away) || (best != NO_PART && !(away < least))) continue;
        best = m, least = away;
        if (c->count > SHORT_DRAW || away == 0.0f) break;
    }
    return best != NO_PART ? best : first;
}

/* The texture coordinates and colours of one paired triangle: all three corners', or none */
static void looks(const GxVtx *o, const GxVtx *c, GxMove *m)
{
    for (u32 set = 0; set < 2u; set++) {
        int slides = 1;
        for (u32 i = 0; i < 3u; i++) {
            const f32 *a = o[i].uv[set], *b = c[i].uv[set];
            f32 qa = a[2] == 0.0f ? 1.0f : a[2], qb = b[2] == 0.0f ? 1.0f : b[2];
            if ((a[2] == 0.0f) != (b[2] == 0.0f) || !(dist(a[0] / qa, b[0] / qb) <= UV_SLIDE) || !(dist(a[1] / qa, b[1] / qb) <= UV_SLIDE)) slides = 0;
        }
        for (u32 i = 0; slides && i < 3u; i++)
            for (u32 k = 0; k < 3u; k++) m[i].uv[set][k] = o[i].uv[set][k] - c[i].uv[set][k];
    }
    for (u32 ch = 0; ch < 2u; ch++) {
        int fades = 1;
        for (u32 i = 0; i < 3u; i++)
            for (u32 k = 0; k < 4u; k++)
                if (abs((int)o[i].col[ch][k] - (int)c[i].col[ch][k]) > COLOUR_MAX) fades = 0;
        for (u32 i = 0; fades && i < 3u; i++) memcpy(m[i].col[ch], o[i].col[ch], 4);
    }
}

static int reserve(u32 n)
{
    if (n > s_ats) {
        u32 *at = (u32 *)realloc(s_at, (size_t)n * sizeof *at);
        if (!at) return 0;
        s_at = at, s_ats = n;
    }
    if (n * 2u > s_places) {
        u32 cap = s_places ? s_places : 65536u;
        while (cap < n * 2u) cap *= 2u;
        Place *p = (Place *)calloc(cap, sizeof *p);
        if (!p) return 0;
        free(s_place);
        s_place = p, s_places = cap, s_scene = 0;
    }
    if (!++s_scene) { /* wrapped: every slot free again */
        memset(s_place, 0, (size_t)s_places * sizeof *s_place);
        s_scene = 1;
    }
    return 1;
}

static u32 place_of(const f32 pos[4])
{
    u32 key[4], h;
    memcpy(key, pos, sizeof key);
    h = (key[0] * 73856093u) ^ (key[1] * 19349663u) ^ (key[2] * 83492791u) ^ (key[3] * 2654435761u);
    h ^= h >> 16, h *= 0x85ebca6bu; /* the low bits of a float are mostly zero: mix the high ones down */
    h ^= h >> 13, h *= 0xc2b2ae35u;
    h ^= h >> 16;
    for (h &= s_places - 1u; s_place[h].scene == s_scene; h = (h + 1u) & (s_places - 1u))
        if (!memcmp(s_place[h].key, key, sizeof key)) return h;
    memset(&s_place[h], 0, sizeof s_place[h]);
    memcpy(s_place[h].key, key, sizeof key);
    s_place[h].scene = s_scene;
    return h;
}

static u32 world_vertices(const GxScene *s)
{
    u32 n = 0;
    for (u32 i = 0; i < s->parts; i++)
        if (s->part[i].world) n += s->part[i].count;
    return n;
}

/* The width or height of the view changed by over a tenth: another shot. A zoom takes many ticks. */
static int projection_jumped(const f32 a[6], const f32 b[6])
{
    return dist(a[0], b[0]) > 0.1f * fabsf(a[0]) || dist(a[2], b[2]) > 0.1f * fabsf(a[2]);
}

/* Each paired triangle's movement goes to the places of its corners. Returns the vertices that found a pair. */
static u32 pair_parts(const GxScene *old, GxScene *s)
{
    u32 from = 0, paired = 0;
    for (u32 i = 0; i < s->parts; i++) {
        const GxPart *c = &s->part[i];
        u32 k = c->world ? match(old, s, c, from) : NO_PART;
        if (k == NO_PART) continue;
        from = k + 1u;
        for (u32 t = 0; t + 2u < c->count; t += 3u) {
            const GxVtx *o = old->vtx + old->part[k].first + t, *v = s->vtx + c->first + t;
            f32 away;
            if (!same_triangle(o, v, &away)) continue;
            paired += 3u;
            looks(o, v, s->move + c->first + t);
            for (u32 j = 0; j < 3u; j++) {
                Place *p = &s_place[s_at[c->first + t + j]];
                for (u32 a = 0; a < 4u; a++) p->d[a] += o[j].pos[a] - v[j].pos[a];
                p->count++;
            }
        }
    }
    return paired;
}

const char *gx_pair(const GxScene *old, GxScene *s)
{
    u32 world = world_vertices(s), before = world_vertices(old);
    int moved = 0;
    if (!world || !before) return "nothing in perspective";
    if (projection_jumped(old->proj, s->proj)) return "a cut: the projection jumped";
    if ((world > CUT_VERTICES || before > CUT_VERTICES) && (world > before * 2u || before > world * 2u)) return "a cut: another scene";
    if (!reserve(s->count)) return "no memory for the pairs";
    memset(s->move, 0, (size_t)s->count * sizeof *s->move);
    for (u32 v = 0; v < s->count; v++) memcpy(s->move[v].col, s->vtx[v].col, sizeof s->move[v].col);
    for (u32 i = 0; i < s->parts; i++) {
        const GxPart *c = &s->part[i];
        for (u32 v = c->first; c->world && v < c->first + c->count; v++) s_at[v] = place_of(s->vtx[v].pos);
    }
    if (pair_parts(old, s) * 2u < world) return "a cut: most of it has no pair";
    for (u32 i = 0; i < s->parts; i++) {
        const GxPart *c = &s->part[i];
        for (u32 v = c->first; c->world && v < c->first + c->count; v++) {
            const Place *p = &s_place[s_at[v]];
            GxMove *m = &s->move[v];
            for (u32 a = 0; p->count && a < 4u; a++) {
                m->pos[a] = p->d[a] / (f32)p->count;
                if (m->pos[a] != 0.0f) moved = 1;
            }
            if (m->uv[0][0] != 0.0f || m->uv[0][1] != 0.0f || memcmp(m->col, s->vtx[v].col, sizeof m->col)) moved = 1;
        }
    }
    return moved ? NULL : "nothing moved";
}
#endif
