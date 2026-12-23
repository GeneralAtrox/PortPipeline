/* The last two scenes' display draws, kept so a picture between them can be drawn (gc_gx_interp.h), and when to.
 *
 * A scene runs from one XFB copy to the next. It is kept only in a live play run with --present interp or auto and an
 * --fps cap above 30, and drawn again only if all of it can be: it starts with the clear of the copy before, no add-on
 * drew into the display or replaced a draw, and it fits. Otherwise that tick is shown as it is, as with --present tick.
 * GC_GX_INTERP=1 blends in any run, for --shot-frames' _mid pictures (debugging runs).
 *
 * Nearest existing: gc_gx_pass.c keeps the same packets, but only until the next read of the display EFB. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "gc_gx_interp.h"
#include "gc_gx_display.h"
#include "gc_gx_fcap.h"
#include "gc_gx_texstore.h"
#include "base.h"

#ifndef GC_GPU_REPLAY
#include "gc_rewind_internal.h"

static GxScene *s_cur, *s_old;
static int s_live, s_mode, s_forced, s_failed;
static int s_on; /* s_cur is being kept */
static u32 s_fps, s_tag;
static struct { u32 count, sig; int world; } s_pending[GX_SCENE_PARTS];
static u32 s_pendings;
static struct { const char *why; u32 n; } s_reason[24];
static u32 s_scenes, s_mids;
static u64 s_pair_ticks;

int gx_interp_option(const char *arg, const char *value)
{
    if (!value) return 0;
    if (!strcmp(arg, "--present")) s_mode = !strcmp(value, "interp") || !strcmp(value, "auto");
    else if (!strcmp(arg, "--fps")) s_fps = (u32)atoi(value);
    else return gx_present_option(arg, value);
    return 2;
}

void gx_interp_allow(int live)
{
    char opt[2];
    s_live = live;
    gx_present_allow(live);
    s_forced = GetEnvironmentVariableA("GC_GX_INTERP", opt, sizeof opt) == 1 && opt[0] == '1';
}

void gx_interp_set(int on) { s_mode = on != 0; }
int gx_interp_mode(void) { return s_mode; }
void gx_interp_set_fps(u32 fps) { s_fps = fps; }
u32 gx_interp_fps(void) { return s_fps; }
int gx_interp_wanted(void) { return !s_failed && (s_forced || (s_live && s_mode && (!s_fps || s_fps > 30u))); }
void gx_interp_tag(u32 tag) { s_tag = tag; }

/* A draw left out for being outside the picture has no pair when it comes in. One further out than a vertex may move
 * could not have been paired anyway. */
f32 gx_interp_slack(void) { return s_on ? 2.0f * GX_MOVE_MAX : 4.0f; }

static GxScene *scene_new(void)
{
    GxScene *s = (GxScene *)calloc(1, sizeof *s);
    if (!s) return NULL;
    s->op = (GxOp *)malloc(GX_SCENE_OPS * sizeof *s->op);
    s->part = (GxPart *)malloc(GX_SCENE_PARTS * sizeof *s->part);
    s->set = (u32(*)[128])calloc(GX_SCENE_SETS, sizeof *s->set);
    s->held = (GxHeld *)calloc(GX_SCENE_HELD, sizeof *s->held);
    if (s->op && s->part && s->set && s->held) return s;
    free(s->op), free(s->part), free(s->set), free(s->held), free(s);
    return NULL;
}

/* An EFB copy only this scene still holds goes back to the pool; the store and the packs own the other textures */
static void empty(GxScene *s)
{
    for (u32 i = 0; i < GX_SCENE_HELD && s->helds; i++) {
        ID3D11ShaderResourceView *view = s->held[i].srv;
        if (!view) continue;
        if (s->held[i].copy) {
            ID3D11Resource *r = NULL;
            ID3D11ShaderResourceView_GetResource(view, &r);
            ID3D11Texture2D *tex = (ID3D11Texture2D *)r;
            gx_surface_give(&tex, &view);
        } else ID3D11ShaderResourceView_Release(view);
        s->held[i].srv = NULL, s->held[i].copy = 0;
        s->helds--;
    }
    if (s->rt) ID3D11RenderTargetView_Release(s->rt);
    s->rt = NULL, s->why = NULL;
    s->count = s->ops = s->parts = s->sets = s->copies = 0;
    s->ok = s->has_proj = s->clears = 0;
}

static int hold(GxScene *s, ID3D11ShaderResourceView *srv, int copy)
{
    u32 i = ((u32)((uintptr_t)srv >> 4) * 2654435761u) >> 20; /* 12 bits: GX_SCENE_HELD */
    while (s->held[i].srv && s->held[i].srv != srv) i = (i + 1u) & (GX_SCENE_HELD - 1u);
    if (!s->held[i].srv) {
        if (s->helds >= GX_SCENE_HELD / 4u * 3u) return 0;
        ID3D11ShaderResourceView_AddRef(srv);
        s->held[i].srv = srv;
        s->helds++;
    }
    s->held[i].copy |= copy;
    return 1;
}

static int room(GxScene *s, u32 n)
{
    u32 want = s->room ? s->room : 65536u;
    while (want - s->count < n) {
        if (want >= 1u << 19) return 0;
        want *= 2u;
    }
    if (want == s->room) return 1;
    GxVtx *v = (GxVtx *)realloc(s->vtx, (size_t)want * sizeof *v);
    if (v) s->vtx = v;
    GxMove *m = (GxMove *)realloc(s->move, (size_t)want * sizeof *m);
    if (m) s->move = m;
    if (!v || !m) return 0;
    s->room = want;
    return 1;
}

void gx_interp_break(const char *why)
{
    if (s_on && !s_cur->why) s_cur->why = why;
}

static u32 mix(u32 h, u32 v)
{
    h = (h ^ v) * 16777619u;
    return h ^ (h >> 15);
}

/* What tells one draw from another: its length, depth and blend modes, stages, texture and tag */
void gx_interp_part(u32 n)
{
    u32 order = g_gx.bp[0x28], map = order & 7u, sig = mix(2166136261u, n);
    if (!s_on || s_cur->why || s_pendings == _countof(s_pending)) return;
    sig = mix(mix(mix(sig, g_gx.bp[0x40]), g_gx.bp[0x41]), g_gx.bp[0x00]);
    if (order >> 6 & 1u) sig = mix(sig, g_gx.bp[map < 4u ? 0x94u + map : 0xB0u + map]);
    s_pending[s_pendings].count = n;
    s_pending[s_pendings].sig = mix(sig, s_tag);
    s_pending[s_pendings].world = !g_gx.xf[0x1026];
    s_pendings++;
    if (!g_gx.xf[0x1026] && !s_cur->has_proj) {
        memcpy(s_cur->proj, g_gx.xf + 0x1020, sizeof s_cur->proj);
        s_cur->has_proj = 1;
    }
}

void gx_interp_parts_done(void) { s_pendings = 0; }

static GxOp *op_new(u32 kind)
{
    GxScene *s = s_cur;
    if (!s_on || s->why) return NULL;
    if (s->ops == GX_SCENE_OPS) {
        gx_interp_break("too many draws");
        return NULL;
    }
    GxOp *o = &s->op[s->ops++];
    memset(o, 0, sizeof *o);
    o->kind = kind;
    return o;
}

void gx_interp_draw(const GxPacket *p, const u32 *words, u32 serial, const GxVtx *v)
{
    GxScene *s = s_cur;
    GxOp *o = op_new(GX_OP_DRAW);
    u32 at, view = 0, n = 0, key[4];
    if (!o) return;
    if (!room(s, p->count)) {
        gx_interp_break("too many vertices");
        return;
    }
    if (!s->sets || serial != s->serial) {
        if (s->sets == GX_SCENE_SETS) {
            gx_interp_break("too many TEV settings");
            return;
        }
        memcpy(s->set[s->sets++], words, GX_TEV_CB_WORDS * sizeof *words);
        s->serial = serial;
    }
    o->p = *p;
    o->p.first = at = s->count, o->p.words = s->sets - 1u;
    for (u32 i = 0; i < 8u; i++)
        if (p->state.srv[i] && !hold(s, p->state.srv[i], p->mirrors >> i & 1)) {
            gx_interp_break("too many textures");
            return;
        }
    memcpy(s->vtx + at, v, p->count * sizeof *v);
    s->count += p->count;
    memcpy(key, &p->view, sizeof key);
    for (u32 i = 0; i < 4u; i++) view = mix(view, key[i]);
    for (u32 i = 0; i < s_pendings; i++) n += s_pending[i].count;
    if (n != p->count || s->parts + s_pendings > GX_SCENE_PARTS) {
        gx_interp_break("draws that cannot be told apart");
        return;
    }
    for (u32 i = 0; i < s_pendings; i++) {
        GxPart *part = &s->part[s->parts++];
        part->first = at, part->count = s_pending[i].count;
        part->sig = mix(s_pending[i].sig, view), part->world = s_pending[i].world;
        at += part->count;
    }
}

void gx_interp_clear(const D3D11_VIEWPORT *view, ID3D11BlendState *blend, ID3D11DepthStencilState *depth, const float factor[4],
                     int both, const u32 area[4])
{
    GxOp *o = op_new(GX_OP_CLEAR);
    if (!o) return;
    o->p.view = *view, o->p.state.blend = blend, o->p.state.depth = depth;
    memcpy(o->p.state.factor, factor, sizeof o->p.state.factor);
    if (s_cur->ops != 1u) return;
    s_cur->clears = both;
    s_cur->cx = area[0], s_cur->cy = area[1], s_cur->cw = area[2], s_cur->ch = area[3];
}

void gx_interp_copy(ID3D11ShaderResourceView *view, const D3D11_BOX *box)
{
    if (!view) return; /* below a pixel: the draws sample the native copy */
    GxOp *o = op_new(GX_OP_COPY);
    if (!o) return;
    if (s_cur->copies == GX_SCENE_COPIES || !hold(s_cur, view, 1)) {
        gx_interp_break("too many EFB copies");
        return;
    }
    s_cur->copies++;
    o->p.state.srv[0] = view;
    o->box = *box;
}

void gx_interp_drop(void)
{
    if (!s_cur || !s_old) return;
    gx_present_hold();
    empty(s_cur), empty(s_old);
    gx_blend_drop();
    gx_interp_break("the display picture was made again");
}

int gx_interp_refuse(const char *why)
{
    u32 i = 0;
    while (i + 1u < _countof(s_reason) && s_reason[i].why && s_reason[i].why != why) i++;
    s_reason[i].why = why;
    s_reason[i].n++;
    return 0;
}

/* Is there a moment to show one at? The thread has one if the cap allows it. Without the thread the one half way goes up at
 * the XFB copy and the scene itself at the next retrace: 60 a second for a game that draws every second retrace, no room
 * for a game that draws at every one. */
static int has_room(void) { return s_forced || gx_present_room() || (gc_cadence() > 1u && (!s_fps || s_fps >= 60u)); }

int gx_interp_finish(u32 x, u32 y, u32 w, u32 h)
{
    GxScene *s = s_cur;
    LARGE_INTEGER a, b;
    if (!s_on) return 0;
    gfx_lock();
    gx_submit_sync();
    gfx_unlock();
    s_scenes++;
    if (gx_between_active()) gx_interp_break("an add-on makes the in-between picture");
    if (gx_recording()) gx_interp_break("a recording");
    if (!s->clears || s->cx > x || s->cy > y || s->cx + s->cw < x + w || s->cy + s->ch < y + h)
        gx_interp_break("it does not start from a cleared picture");
    s->x = x, s->y = y, s->w = w, s->h = h;
    s->ok = !s->why;
    if (!s->ok) return gx_interp_refuse(s->why);
    if (!s_old->ok) return gx_interp_refuse("the scene before it was not kept");
    if (gc_state_busy() || port_speed_rate() != 1u) return gx_interp_refuse("not at normal speed");
    if (!has_room()) return gx_interp_refuse("no retrace to show one at");
    if (!gx_blend_ready()) {
        s_failed = 1;
        return gx_interp_refuse("no in-between target");
    }
    QueryPerformanceCounter(&a);
    const char *why = gx_pair(s_old, s);
    QueryPerformanceCounter(&b);
    s_pair_ticks += (u64)(b.QuadPart - a.QuadPart);
    return why ? gx_interp_refuse(why) : 1;
}

int gx_interp_mid(void)
{
    gx_blend_aim(s_cur);
    if (!gx_blend_build(s_cur)) return 0;
    gfx_lock();
    gx_blend_draw(0.5f);
    gfx_unlock();
    s_mids++;
    return 1;
}

void gx_interp_begin(void)
{
    int on = gx_interp_wanted() && gx_display_rt;
    if (!s_on && !on) return;
    if (!s_cur) s_cur = scene_new();
    if (!s_old) s_old = scene_new();
    if (!s_cur || !s_old) {
        port_log("gx: no memory for in-between frames\n");
        s_failed = 1;
        return;
    }
    GxScene *next = s_old;
    s_old = s_cur, s_cur = next;
    empty(s_cur);
    if (!on) empty(s_old);
    s_on = on;
}

GxScene *gx_interp_last(void) { return s_on && s_old->ok ? s_old : NULL; }

void gx_interp_report(void)
{
    LARGE_INTEGER f;
    if (!s_scenes) return;
    gx_present_report();
    QueryPerformanceFrequency(&f);
    port_log("gx in-between: %u scenes kept, %u blended half way by the tick; pairing took %.2f ms a scene\n", s_scenes, s_mids,
             (double)s_pair_ticks * 1000.0 / (double)f.QuadPart / s_scenes);
    for (u32 i = 0; i < _countof(s_reason) && s_reason[i].why; i++)
        port_log("gx in-between: %u shown as drawn: %s\n", s_reason[i].n, s_reason[i].why);
}
#endif
