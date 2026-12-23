/* The Scrubber's draw-id picking on the Xbox's Direct3D 11 renderer (base scrub_pick.h): while a frame is recorded, each
 * draw into the back buffer or a full-size offscreen target is drawn once more before its real draw, with its PICK build
 * (XBP_DRAW_PICK in xbp_d3d_shader.h: the same combiner, alpha test and discard, then the draw's id into the pick targets
 * for each pixel that passes the depth test; no colour). One id per guest draw: every scissor band shares it.
 * Armed at a frame's first full-size draw (g_scrub_arm_next) and finished at the present; nothing is kept between frames. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xbp_d3d.h"
#include "present.h"
#include "scrub_pick.h"
#include "rewind_preview.h"

u32 xbp_call_stack(u32 *out, u32 n); /* xbp_call.c: the guest call stack, innermost first */

static ID3D11PixelShader *s_ps[2];
static int s_fresh = 1; /* no full-size draw since the last present */

static u32 fnv(u32 h, u32 v) { return (h ^ v) * 16777619u; }

/* The PICK build of a draw shader: the base's prelude (PICK_PASS, the targets, scrub_pick_write) before its source. */
static ID3D11PixelShader *pick_ps(int program)
{
    if (!s_ps[program]) {
        ID3D11VertexShader *vs = NULL;
        const char *prelude = scrub_pick_prelude(), *src = xbp_pick_source(program);
        size_t a = strlen(prelude), b = strlen(src);
        char *text = malloc(a + b + 1);
        if (!text) return NULL;
        memcpy(text, prelude, a), memcpy(text + a, src, b + 1);
        (void)gfx_shaders(text, program ? "xbp_pick_program" : "xbp_pick_main", &vs, &s_ps[program]);
        free(text);
        if (vs) ID3D11VertexShader_Release(vs);
    }
    return s_ps[program];
}

static const char *format_name(u32 fmt)
{
    static const struct { u32 fmt; const char *name; } names[] = {
        {0x00, "L8_SW"}, {0x01, "AL8_SW"}, {0x02, "A1R5G5B5_SW"}, {0x03, "X1R5G5B5_SW"}, {0x04, "A4R4G4B4_SW"},
        {0x05, "R5G6B5_SW"}, {0x06, "A8R8G8B8_SW"}, {0x07, "X8R8G8B8_SW"}, {0x0B, "P8_SW"}, {0x0C, "DXT1"},
        {0x0E, "DXT3"}, {0x0F, "DXT5"}, {0x10, "A1R5G5B5"}, {0x11, "R5G6B5"}, {0x12, "A8R8G8B8"},
        {0x13, "L8"}, {0x19, "A8_SW"}, {0x1A, "A8L8_SW"}, {0x1B, "AL8"}, {0x1C, "X1R5G5B5"}, {0x1D, "A4R4G4B4"},
        {0x1E, "X8R8G8B8"}, {0x1F, "A8"}, {0x20, "A8L8"}, {0x24, "YUY2"}, {0x25, "UYVY"}, {0x28, "V8U8_SW"},
        {0x2E, "D24S8"}, {0x3A, "A8B8G8R8_SW"}, {0x3B, "B8G8R8A8_SW"}, {0x3C, "R8G8B8A8_SW"}, {0x3F, "A8B8G8R8"},
        {0x40, "B8G8R8A8"}, {0x41, "R8G8B8A8"},
    };
    for (u32 i = 0; i < _countof(names); i++)
        if (names[i].fmt == fmt) return names[i].name;
    return "?";
}

static const char *wrap_name(u32 mode)
{
    static const char *const names[] = {"?", "wrap", "mirror", "clamp", "border", "clamp_edge"};
    return mode < _countof(names) ? names[mode] : "?";
}

/* Where a bound view's texels came from: a render target, a depth buffer, or neither (NULL). */
static const char *rendered_source(void *srv)
{
    ID3D11Resource *res = NULL;
    D3D11_TEXTURE2D_DESC d = {0};
    D3D11_SHADER_RESOURCE_VIEW_DESC view = {0};
    ID3D11ShaderResourceView_GetDesc((ID3D11ShaderResourceView *)srv, &view);
    ID3D11ShaderResourceView_GetResource((ID3D11ShaderResourceView *)srv, &res);
    if (res) {
        ID3D11Texture2D_GetDesc((ID3D11Texture2D *)res, &d);
        ID3D11Resource_Release(res);
    }
    if (view.Format == DXGI_FORMAT_R24_UNORM_X8_TYPELESS) return "depth";
    return d.BindFlags & D3D11_BIND_RENDER_TARGET ? "rtt" : NULL;
}

static void describe_textures(ScrubDrawInfo *d, const XbpPickArgs *a)
{
    static const char *const mips[] = {"mip none", "mip point", "mip lin"};
    for (u32 i = 0; i < 4; i++) {
        const XbpTexInfo *info;
        const char *source;
        const u32 *tss = g_xd.tss[i];
        void *srv = a->srv[i] ? a->srv[i] : a->srv[4u + i];
        ScrubTexInfo *t;
        int replaced = 0;
        if (!(a->textures & (1u << i)) || !srv) continue;
        info = &a->heads[i].t;
        t = &d->tex[d->tex_count++];
        t->slot = i, t->guest_addr = info->data, t->w = info->w, t->h = info->h, t->fmt = info->fmt, t->mips = info->levels;
        t->hash = fnv(fnv(fnv(2166136261u, info->data), info->fmt), info->w << 16 | info->h);
        snprintf(t->fmt_name, sizeof t->fmt_name, "%s%s", format_name(info->fmt), info->cube ? " cube" : "");
        snprintf(t->uv_smp, sizeof t->uv_smp, "%s/%s %s", wrap_name(tss[0]), wrap_name(tss[1]), mips[tss[5] > 2u ? 2u : tss[5]]);
        source = rendered_source(srv);
        if (!source) {
            t->key64 = xbp_tex_key(&a->heads[i], i, srv, &replaced);
            source = replaced ? "replaced by the texture hook" : "ram";
        }
        snprintf(t->src_pack, sizeof t->src_pack, "%s", source);
    }
    d->tex_total = d->tex_count;
}

static void describe_shaders(ScrubDrawInfo *d, const XbpPickArgs *a)
{
    const u32 *def = xbp_ps_definition(g_xd.pshader), at = (g_xd.vshader - XBP_VSH_HANDLE0) / 2u;
    u32 h = 2166136261u, stages = 0;
    if ((g_xd.vshader & 1u) && at < VSH_MAX && g_xbp_vsh[at]) {
        const XbpVsh *vs = g_xbp_vsh[at];
        for (u32 i = 0; i < vs->n && i < INSN_MAX; i++)
            for (u32 k = 0; k < 4; k++) h = fnv(h, vs->code[i][k]);
        for (u32 i = 0; i < 16; i++)
            if (vs->in[i].used) h = fnv(fnv(fnv(fnv(h, i), vs->in[i].stream), vs->in[i].offset), vs->in[i].type);
        snprintf(d->vs_desc, sizeof d->vs_desc, "program 0x%x, %u ops", g_xd.vshader, vs->n);
    } else {
        h = fnv(h, g_xd.vshader);
        snprintf(d->vs_desc, sizeof d->vs_desc, "FVF 0x%x", g_xd.vshader);
    }
    d->shader_vs_hash = h;
    h = 2166136261u;
    if (a->program && def) { /* the combiners without their constants (words 10-25, 43, 44), which change per draw */
        for (u32 i = 0; i < XBP_PS_DEF_WORDS; i++)
            if ((i < 10u || i > 25u) && i != 43u && i != 44u) h = fnv(h, def[i]);
        snprintf(d->ps_desc, sizeof d->ps_desc, "combiners 0x%08x", g_xd.pshader);
    } else {
        for (; stages < 4u && g_xd.tss[stages][12] > 1u; stages++)
            for (u32 k = 12; k <= 20; k++) h = fnv(h, g_xd.tss[stages][k]);
        snprintf(d->ps_desc, sizeof d->ps_desc, "fixed, %u stages", stages);
    }
    d->shader_ps_hash = h;
}

/* Which vertex path drew it, and for the CPU's why the GPU did not. */
static void describe_path(ScrubDrawInfo *d, const XbpPickArgs *a, float widen)
{
    static const char *const path[VP_COUNT] = {"program", "fixed", "FVF", "push buffer", "unavailable", "diagnostics",
                                               "unsupported", "point scale", "spot light", "indices", "declaration limit", "failed",
                                               "pending", "UI", "span", "upload", "FVF", "FVF RHW"};
    u32 w, h;
    snprintf(d->vpath, sizeof d->vpath, "%s: %s", a->gpu ? "GPU" : "CPU", (u32)g_xbp_vertex_path < VP_COUNT ? path[g_xbp_vertex_path] : "?");
    if (a->scene) snprintf(d->wide, sizeof d->wide, "hor_plus_3d(%.3f)", (double)widen);
    else snprintf(d->wide, sizeof d->wide, "%s", a->fitted ? "ui_fitted_4_3" : a->wide ? "fullscreen_span" : "1:1");
    snprintf(d->geo, sizeof d->geo, "%s", a->topo == XG_TRIS ? "triangles" : a->topo == XG_LINES ? "lines" : "points");
    xbp_target_size(&w, &h);
    if (a->back) snprintf(d->rt_desc, sizeof d->rt_desc, "back buffer %ux%u", w, h);
    else snprintf(d->rt_desc, sizeof d->rt_desc, "offscreen 0x%08x %ux%u", g_xd.rt, w, h);
}

static void describe_state(ScrubDrawInfo *d, u32 blend, u32 depth_test)
{
    static const char *const cmp[8] = {"never", "less", "equal", "less_equal", "greater", "not_equal", "greater_equal", "always"};
    const u32 *st = g_xd.simple;
    if (blend) snprintf(d->blend, sizeof d->blend, "src 0x%x, dst 0x%x, op 0x%x", st[0x11], st[0x12], st[0x14]);
    else snprintf(d->blend, sizeof d->blend, "off");
    if (depth_test) snprintf(d->depth, sizeof d->depth, "%s, write %s", cmp[st[0x15] & 7u], st[0x17] ? "on" : "off");
    else snprintf(d->depth, sizeof d->depth, "off");
    if (st[0] & 1u) snprintf(d->alpha_test, sizeof d->alpha_test, "%s ref %u", cmp[st[0xF] & 7u], st[0x10] & 255u);
    else snprintf(d->alpha_test, sizeof d->alpha_test, "off");
    if (g_xd.stencil)
        snprintf(d->stencil, sizeof d->stencil, "%s ref %u mask %02x write %02x", cmp[st[0x19] & 7u], st[0x1A] & 255u,
                 st[0x1B] & 255u, st[0x18] & 255u);
    if (g_xd.fog.enable) snprintf(d->fog, sizeof d->fog, "on, %06x", g_xd.fog.color & 0xffffffu);
    else snprintf(d->fog, sizeof d->fog, "off");
    snprintf(d->cull, sizeof d->cull, "%s", g_xd.cull == 0x900u ? "front" : g_xd.cull == 0x901u ? "back" : "none");
    if (g_xd.scissor_count) {
        d->scissor[0] = g_xd.scissor_rects[0][0], d->scissor[1] = g_xd.scissor_rects[0][1];
        d->scissor[2] = g_xd.scissor_rects[0][2] - g_xd.scissor_rects[0][0], d->scissor[3] = g_xd.scissor_rects[0][3] - g_xd.scissor_rects[0][1];
    }
    for (u32 i = 0; i < 4; i++) d->viewport[i] = d->guest_vp[i] = (int)g_xd.vp[i];
}

/* A blend that only darkens what is there, by the draw's colour or by the inverse of its alpha: a shadow's */
static int darkens(void)
{
    u32 src = g_xd.simple[0x11], dst = g_xd.simple[0x12];
    return (!src && dst >= 0x300u && dst <= 0x303u) || (src == 0x306u && !dst);
}

static void describe(ScrubDrawInfo *d, const XbpPickArgs *a)
{
    u32 blend = g_xd.simple[1] & 1u, depth_test = g_xd.zenable != 0, stack[8], n = xbp_call_stack(stack, 8);
    int depth_off = !depth_test || (g_xd.simple[0x15] & 7u) == 7u;
    memset(d, 0, sizeof *d);
    if (a->composite && depth_off) d->pass_type = SCRUB_POST; /* a full-size target put back on a full-size one */
    else if (blend && !depth_off && !g_xd.simple[0x17] && darkens()) d->pass_type = SCRUB_SHADOW;
    else d->pass_type = !blend ? SCRUB_OPAQUE : depth_test ? SCRUB_ALPHA : SCRUB_HUD;
    d->prim = a->topo == XG_TRIS ? 4u : a->topo == XG_LINES ? 2u : 1u; /* a D3D11 list topology */
    d->alpha_cut = blend && (g_xd.simple[0x11] == 0x302u || g_xd.simple[0x12] == 0x303u); /* blends by source alpha */
    d->vtx_count = a->nv, d->tri_count = a->topo == XG_TRIS ? a->ni / 3u : 0;
    describe_shaders(d, a);
    describe_textures(d, a);
    describe_path(d, a, xbp_d3d_scene_widen());
    describe_state(d, blend, depth_test);
    if (n) {
        d->guest_pc = stack[0], d->caller_n = n;
        memcpy(d->caller_stack, stack, n * sizeof stack[0]);
    }
}

/* In xbp_gpu_draw with the draw's state bound, just before its real draw (under gfx_lock). A game may draw its whole
 * scene into a full-size offscreen target and then copy it, so those draws are part of the picked frame too. */
void xbp_pick_draw(const XbpPickArgs *a)
{
    ScrubDrawInfo info;
    ID3D11PixelShader *ps;
    u32 id;
    if (!a->on_full) return; /* a small offscreen pass, often drawn first, is not part of the picked frame and does not start it */
    if (!g_scrub_arm_next && !g_scrub_pick_active) {
        s_fresh = 0; /* armed after this draw, the Scrubber waits for the next whole frame */
        return;
    }
    if (g_scrub_arm_next && s_fresh) {
        ID3D11RenderTargetView *rtv = NULL;
        ID3D11Resource *res = NULL;
        D3D11_TEXTURE2D_DESC d = {0};
        ID3D11DeviceContext_OMGetRenderTargets(g_gfx.ctx, 1, &rtv, NULL);
        if (rtv) ID3D11RenderTargetView_GetResource(rtv, &res);
        if (res) ID3D11Texture2D_GetDesc((ID3D11Texture2D *)res, &d);
        if (res && d.SampleDesc.Count == 1) g_scrub_near_high = 0, scrub_pick_begin_frame(d.Width, d.Height); /* a smaller depth is nearer */
        if (res) ID3D11Resource_Release(res);
        if (rtv) ID3D11RenderTargetView_Release(rtv);
    }
    s_fresh = 0;
    if (!g_scrub_pick_active) return;
    describe(&info, a);
    id = scrub_pick_add_draw(&info);
    ps = id ? pick_ps(a->program != 0) : NULL;
    if (!ps || !scrub_pick_begin_draw(id, ps)) return;
    xbp_scissor_draw(g_gfx.ctx, a->ni, a->first, a->sx, a->sy);
    scrub_pick_end_draw();
}

/* In xbp_gpu_present once the frame is final: r, where the screen sits in the draw target (x, y, w, h). */
void xbp_pick_present(const u32 r[4])
{
    if (!g_scrub_arm_next) scrub_pick_begin_frame(0, 0); /* unarmed it only notes that this console picks: the window Scrubber holds */
    if (!g_scrub_pick_active) rewind_preview_unarmed();
    else {
        u32 fw = g_gfx.frame_w, dw = g_gfx.draw_w ? g_gfx.draw_w : 1, fh = g_gfx.frame_h, dh = g_gfx.draw_h ? g_gfx.draw_h : 1;
        scrub_pick_set_view_rect(r[0] * fw / dw, r[1] * fh / dh, r[2] * fw / dw, r[3] * fh / dh);
        scrub_pick_end_frame();
        for (u32 i = 0; i < 2; i++)
            if (s_ps[i]) ID3D11PixelShader_Release(s_ps[i]), s_ps[i] = NULL;
    }
    s_fresh = 1;
    if (g_scrub_replaying) rewind_preview_frame(port_vblank_count() + 1u); /* counted after the present (xbp_tick_end) */
}
