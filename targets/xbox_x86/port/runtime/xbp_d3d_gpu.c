/* D3D8's picture on the base's Direct3D 11 (xbp_d3d.h): the back buffer and its depth buffer are host targets at the
 * title's size. D3DDevice_Swap copies the back buffer into the base's frame and shows it. */
#include <windows.h>
#include <string.h>
#include "xbp_d3d.h"
#include "xbp_display.h"
#include "present.h"
#include "host.h"
#include "frame_capture.h"
#include "qa_step.h"
#include "xbp_local.h"
#include "xbp_late.h"
#ifndef XBP_GPU_REPLAY
#include "draw_split.h"
#include "xbp_net.h"
#include "xbp_rewind_internal.h"
#endif
#define RING_V 65536u
#define RING_I 196608u
#define NCACHE 64u

typedef struct ColorSurface {
    ID3D11Texture2D *resolved, *ms, *native;
    ID3D11RenderTargetView *rtv, *native_rtv;
    ID3D11ShaderResourceView *srv, *native_srv;
    int dirty;
} ColorSurface;
static ColorSurface s_back;
typedef struct Scanout {
    u32 rect[4], width, height;
    int valid;
} Scanout;
static Scanout s_scanout; /* unchanged back buffer and no independent overlay since the last composite */
static ID3D11Texture2D *s_ds;
static ID3D11ShaderResourceView *s_vb_srv;
static ID3D11DepthStencilView *s_dsv;
static ID3D11Buffer *s_vb, *s_ib, *s_cb;
static ID3D11VertexShader *s_vs, *s_bvs;
static ID3D11PixelShader *s_ps, *s_bps;
static ID3D11SamplerState *s_samp[3][3][3];
static u32 s_vpos, s_ipos, s_w, s_h, s_no_overwrite;
#include "xbp_d3d_draw_state.h"
static int s_ok;
static u32 s_width, s_height, s_samples;
static void xbp_d3d_dirty_reset(void);
#include "xbp_d3d_scale.h"
#include "xbp_d3d_targets.h"

static u32 s_bkey[NCACHE];
static ID3D11BlendState *s_bs[NCACHE];
static ID3D11DepthStencilState *s_dss[NCACHE];
static ID3D11RasterizerState *s_rs[NCACHE];

#include "xbp_d3d_shader_cache.h"
#include "xbp_d3d_lines.h"
#include "xbp_d3d_pipeline.h"
#include "xbp_d3d_buffers.h"

int xbp_gpu_init(u32 w, u32 h)
{
    xbp_d3d_dirty_reset();
    if (s_ok || !g_gfx.dev) return s_ok;
    xbp_pack_init();
    s_w = w, s_h = h;
    s_ok = make_buffers() && make_targets() && pipeline_start();
    port_log("d3d: Direct3D 11 pipeline %s (%ux%u, ring writes %s)\n", s_ok ? "ready" : "NOT made", w, h,
             s_no_overwrite ? "without waits" : "discarding");
    xbp_local.seat_view = 0;
    xbp_gpu_clear(0xF3u, 0xFF000000u, 1.0f, 0);
    return s_ok;
}

int xbp_gpu_ready(void) { return s_ok; }
void *xbp_gpu_target(void)
{
    if (s_back.ms) {
        gfx_lock();
        resolve_color(&s_back);
        gfx_unlock();
    }
    return s_back.resolved;
}

/* --headless-skip-draw: the back buffer of a blank nobody will look at is not drawn. An offscreen target (a shadow, a
 * portrait) keeps its picture for later frames, so it is always drawn; so is everything a visibility test counts. */
static int unseen(float *offset_x)
{
    if (xbp_local.hide_draw) xbp_local.seat_view = 1; /* stays: a title may clear its filter before Swap */
    if (xbp_local.hide_draw && !xbp_query_counting() && xbp_local.hide_draw(offset_x)) return 1;
    return qa_step_skip_draw() && g_xd.rt == g_xd.backbuffer && !xbp_query_counting() && !g_xbp_passes_on &&
           !g_xbp_pack_armed && g_xbp_max_draw == ~0u && !xbp_shot_listed();
}

void xbp_gpu_clear(u32 flags, u32 argb, f32x z, u32 stencil)
{
    float col[4] = {((argb >> 16) & 255u) / 255.0f, ((argb >> 8) & 255u) / 255.0f, (argb & 255u) / 255.0f, (argb >> 24) / 255.0f};
    UINT ds = ((flags & 1u) ? D3D11_CLEAR_DEPTH : 0) | ((flags & 2u) ? D3D11_CLEAR_STENCIL : 0);
    ID3D11RenderTargetView *rtv;
    ID3D11DepthStencilView *dsv;
    XBP_DRAW_TIME(1);
    if (g_fcap_on && s_ok) xbp_fcap_clear(flags, argb, z, stencil);
    if (!s_ok || unseen(NULL)) { XBP_DRAW_TIME(0); return; }
    gfx_lock();
    rtv = render_target(), dsv = depth_target();
    if (g_xbp_passes_on) xbp_passes_clear(rtv, flags, argb);
    if (rtv && (flags & 0xF0u)) ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, rtv, col);
    if (dsv && ds) ID3D11DeviceContext_ClearDepthStencilView(g_gfx.ctx, dsv, ds, z < 0 ? 0 : z > 1 ? 1 : z, (UINT8)stencil);
    gfx_unlock();
    XBP_DRAW_TIME(0);
}

static D3D11_BLEND blend_of(u32 v)
{
    switch (v) {
    case 0: return D3D11_BLEND_ZERO;
    case 1: return D3D11_BLEND_ONE;
    case 0x300: return D3D11_BLEND_SRC_COLOR;
    case 0x301: return D3D11_BLEND_INV_SRC_COLOR;
    case 0x302: return D3D11_BLEND_SRC_ALPHA;
    case 0x303: return D3D11_BLEND_INV_SRC_ALPHA;
    case 0x304: return D3D11_BLEND_DEST_ALPHA;
    case 0x305: return D3D11_BLEND_INV_DEST_ALPHA;
    case 0x306: return D3D11_BLEND_DEST_COLOR;
    case 0x307: return D3D11_BLEND_INV_DEST_COLOR;
    case 0x308: return D3D11_BLEND_SRC_ALPHA_SAT;
    case 0x8001: case 0x8003: return D3D11_BLEND_BLEND_FACTOR;
    default: return D3D11_BLEND_INV_BLEND_FACTOR;
    }
}

static int slot(u32 *keys, void **objs, u32 key)
{
    for (u32 i = 0; i < NCACHE; i++)
        if (objs[i] && keys[i] == key) return (int)i;
    for (u32 i = 0; i < NCACHE; i++)
        if (!objs[i]) return keys[i] = key, -(int)i - 1;
    /* On eviction the key must follow the replacement. Otherwise an
     * alpha draw can pick up the opaque state that displaced its entry. */
    u32 victim = key % NCACHE;
    keys[victim] = key;
    return -1 - (int)victim;
}
#include "xbp_d3d_blend.h"
#include "xbp_d3d_depth.h"

#include "xbp_d3d_dirty.h"

#include "xbp_d3d_index.h"
#include "xbp_d3d_rects.h"
#include "xbp_d3d_upload.h"
#include "xbp_d3d_gv_gpu.h"
#include "xbp_d3d_gv_stats.h"
#include "xbp_d3d_constants.h"

void xbp_gpu_draw(const XbpIndices *ix, const XbpHv *v, u32 nv, int pre, const XbpVshBatch *job)
{
    u32 ni = index_count(ix->prim, ix->count);
    int topo = ix->prim <= 1u ? XG_POINTS : ix->prim <= 4u ? XG_LINES : XG_TRIS;
    ID3D11DeviceContext *c = g_gfx.ctx;
    const u32 *program = xbp_ps_definition(g_xd.pshader);
    int sprite = topo == XG_POINTS && g_xd.point.sprite == 1u;
    u32 textures = 0, slots = program || sprite ? 4u : 1u, depth_sample = 0;
    int composite = 0;
    ID3D11PixelShader *ps;
    ID3D11ShaderResourceView *srv[8] = {NULL}, *none[8] = {NULL};
    ID3D11RenderTargetView *rtv;
    ID3D11DepthStencilView *dsv;
    D3D11_VIEWPORT vp;
    XbpTexInfo ti[4] = {{0}};
    XbpTexHead heads[4]; /* read only where a textures bit says a stage was bound */
    u32 ibase;
    ID3D11SamplerState *samp[4] = {NULL};
    float offset_x = 0;
    gv_count();
    if (!s_ok || !ni || ix->count > RING_I + 2u || (!g_xbp_gv && nv > RING_V) || ni > RING_I || unseen(&offset_x)) return;
    u32 kind = !program ? 0u : detail_blend(program) ? 2u : 1u;
    ps = draw_shader(program, kind);
    if (!ps) return;
    while (!program && slots < 4u && g_xd.tss[slots][12] > 1u) slots++;
    for (u32 i = 0; i < slots; i++) {
        u32 mode = program ? (program[54] >> (5u * i)) & 31u : 1u;
        if (mode != 1u && mode != 3u && mode != 6u && mode != 7u && mode != 9u && mode != 14u &&
            !(i == 3u && mode == 0x0Cu)) continue;
        xbp_tex_head(g_xd.tex[i], &heads[i]);
        srv[i] = offscreen_srv(&heads[i], &composite);
        if (!srv[i] && (srv[i] = depth_srv(&heads[i])) != NULL) depth_sample = 1;
        if (!srv[i]) srv[i] = (ID3D11ShaderResourceView *)xbp_tex_view(&heads[i], i);
        if (srv[i]) textures |= 1u << i, ti[i] = heads[i].t;
        if (ti[i].swizzled || ti[i].dxt) ti[i].w = ti[i].h = 0;
        if (srv[i] && ti[i].cube) {
            srv[4u + i] = srv[i], srv[i] = NULL;
            textures |= 16u << i;
        }
    }
    if ((g_fcap_on || g_xbp_max_draw != ~0u) && !xbp_fcap_draw(topo, v, nv, ni, pre, srv[0] ? srv[0] : srv[4])) return;
    gfx_lock();
    if (depth_sample) {
        ID3D11DeviceContext_PSSetShaderResources(c, 0, 8, none);
        ID3D11DeviceContext_OMSetRenderTargets(c, 0, NULL, NULL);
        memset(s_bound_srv, 0, sizeof s_bound_srv);
        s_bound_rtv = NULL, s_bound_dsv = NULL;
        if (s_back.ms) resolve_depth();
        else ID3D11DeviceContext_CopyResource(c, (ID3D11Resource *)s_depth_sample, (ID3D11Resource *)s_ds);
    }
    if ((rtv = render_target()) == NULL) {
        ++g_xd.skipped_rt;
        gfx_unlock();
        return;
    }
    int full = rtv == s_back.rtv || full_size(g_xd.rt);
    int own = xbp_display.horplus && xbp_display.title_view;
    int wide = full && xbp_display.horplus && !own && (view_ratio() != 1 || g_wide_check) && nv, scene = 0;
    for (u32 i = 0; i < slots; i++) samp[i] = sampler(g_xd.tss[i][0], g_xd.tss[i][1], g_xd.tss[i][5]);
    if (g_xbp_gv) scene = wide && g_xbp_gv->scene;
    s_rects = !g_xbp_gv && !job && !program && topo == XG_TRIS && full && (s_width > s_w || s_height > s_h) && (textures & 0xF1u) == 1u &&
              rect_texture(srv[0], &heads[0].t, g_xd.tss[0][5]) && rect_limits(v, nv, ix, ni, pre, &heads[0].t, ti[0].w != 0);
    if (g_xbp_gv ? !gv_buffers(ix, ni, ti, slots, sprite || program, scene, pre, &ibase)
                 : !hv_buffers(v, nv, ix, ni, ti, slots, sprite || program, pre, wide, &scene, &ibase, job)) goto upload_failed;
    if (s_rects) textures |= 512u;
    if (pre) {
        u32 w, h;
        xbp_target_size(&w, &h);
        vp.TopLeftX = 0, vp.TopLeftY = 0, vp.Width = (f32)w, vp.Height = (f32)h, vp.MinDepth = 0, vp.MaxDepth = 1;
    }
    else vp.TopLeftX = g_xd.vp[0], vp.TopLeftY = g_xd.vp[1], vp.Width = g_xd.vp[2], vp.Height = g_xd.vp[3], vp.MinDepth = g_xd.vp[4], vp.MaxDepth = g_xd.vp[5];
    /* D3D11 samples at n + 0.5. Translate the guest viewport once, in
     * guest pixels, including programs which already emitted screen XY. */
    if (xbp_display.integer_centers) {
        vp.TopLeftX += 0.5f;
        vp.TopLeftY += 0.5f;
    }
    vp.TopLeftX += offset_x;
    if (full) scale_view(&vp);
    int fitted = wide && !scene && !composite && !covers_screen(v, nv, textures != 0);
    if (fitted) fit_ui(&vp);
    float width = topo == XG_LINES ? (float)(g_xd.simple[0x20] & 511u) * 0.125f : 1.0f;
    if (full && topo != XG_TRIS) width *= (float)s_height / (float)s_h;
    ID3D11GeometryShader *expand = topo == XG_POINTS || width > 1.0f ? expand_shader(topo) : NULL;
    if (sprite) textures |= 0x100u; /* generated coordinates, even at native resolution */
    if (!update_constants(program, kind, textures, ti, expand ? &vp : NULL, width)) goto upload_failed;
    xbp_query_draw(full ? query_density(scene || fitted || own) : 1.0);
    dsv = depth_target();
    if (rtv != s_bound_rtv || dsv != s_bound_dsv) {
        ID3D11DeviceContext_PSSetShaderResources(c, 0, 8, none);
        ID3D11DeviceContext_OMSetRenderTargets(c, 1, &rtv, dsv);
        s_bound_rtv = rtv, s_bound_dsv = dsv;
        memset(s_bound_srv, 0, sizeof s_bound_srv);
    }
    bind_draw_state(c, topo, &vp, ps);
    if (!s_draw_pipeline_bound || s_draw_changed) bind_constants(c, 0);
    if (!s_draw_pipeline_bound) {
        ID3D11DeviceContext_IASetInputLayout(c, NULL);
        ID3D11DeviceContext_IASetIndexBuffer(c, s_ib, DXGI_FORMAT_R32_UINT, 0);
        ID3D11DeviceContext_VSSetShader(c, s_vs, NULL, 0);
        ID3D11DeviceContext_VSSetShaderResources(c, 1, 1, &s_vb_srv);
        s_draw_pipeline_bound = 1, s_vs_bound = s_vs, s_ib_bound = s_ib, s_gv_bound = 0;
        memset(s_bound_samp, 0, sizeof s_bound_samp);
    }
    gv_bind(c);
    if (memcmp(srv, s_bound_srv, sizeof srv)) {
        ID3D11DeviceContext_PSSetShaderResources(c, 0, 8, srv);
        memcpy(s_bound_srv, srv, sizeof srv);
    }
    if (memcmp(samp, s_bound_samp, slots * sizeof *samp)) {
        ID3D11DeviceContext_PSSetSamplers(c, 0, slots, samp);
        memcpy(s_bound_samp, samp, slots * sizeof *samp);
    }
    if (g_xbp_passes_on) xbp_passes_draw(rtv, topo, v, nv, ni, pre);
    if (expand) {
        ID3D11DeviceContext_GSSetShader(c, expand, NULL, 0);
        bind_constants(c, 1);
    }
    float sx = full ? (float)s_width / (float)s_w : 1.0f, sy = full ? (float)s_height / (float)s_h : 1.0f;
    if (g_xbp_chan_on) xbp_chan_draw(ps == s_program, ni, ibase, sx, sy);
    xbp_pick_draw(&(XbpPickArgs){full && !s_back.ms, rtv == s_back.rtv, composite, scene, fitted, wide, g_xbp_gv != NULL, ps == s_program,
                                 topo, nv, ni, ibase, textures, sx, sy, heads, (void *const *)srv}); /* the Scrubber's pass */
    xbp_scissor_draw(c, ni, ibase, sx, sy);
    if (g_xbp_gv && g_xbp_gv->check) gv_check(c, pre, scene, ti, slots, sprite || program);
    if (fcap_draw_sink && !g_fcap_on && g_xbp_max_draw == ~0u)
        xbp_fcap_draw(topo, v, nv, ni, pre, srv[0] ? srv[0] : srv[4]);
    if (expand) ID3D11DeviceContext_GSSetShader(c, NULL, NULL, 0);
    gfx_unlock();
    return;

upload_failed:
    if (g_xbp_gv) {
        g_xbp_gv->retry = 1;
        g_xd.draws--;
        s_paths.draws[g_xbp_vertex_path]--;
        if (xbp_query_counting()) s_paths.query_gpu--;
    }
    gfx_unlock();
}

/* Rewind can reproduce an unadorned scanout from the exact saved back buffer and original rectangle. */
static void composite_frame(const u32 *r, int live)
{
    static const float black[4] = {0, 0, 0, 1};
    ID3D11DeviceContext *c = g_gfx.ctx;
    ID3D11ShaderResourceView *none[8] = {NULL};
    D3D11_VIEWPORT vp;
    ID3D11DeviceContext_ClearRenderTargetView(c, g_gfx.draw_rtv, black);
    resolve_color(&s_back);
    vp.TopLeftX = (f32)r[0], vp.TopLeftY = (f32)r[1], vp.Width = (f32)r[2], vp.Height = (f32)r[3], vp.MinDepth = 0, vp.MaxDepth = 1;
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &g_gfx.draw_rtv, NULL);
    ID3D11DeviceContext_OMSetBlendState(c, NULL, NULL, 0xFFFFFFFFu);
    ID3D11DeviceContext_OMSetDepthStencilState(c, NULL, 0);
    ID3D11DeviceContext_RSSetState(c, NULL);
    ID3D11DeviceContext_RSSetViewports(c, 1, &vp);
    ID3D11DeviceContext_IASetInputLayout(c, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(c, s_bvs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, s_bps, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &s_back.srv);
    ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &s_samp[2][2][0]);
    ID3D11DeviceContext_Draw(c, 3, 0);
    if (live) draw_overlay(r);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 8, none);
    xbp_d3d_dirty_reset();
    gfx_resolve();
    if (live) xbp_local_overlay(), xbp_pick_present(r);
}

void xbp_gpu_present(void)
{
    if (g_fcap_on) xbp_fcap_present();
    if (g_xbp_passes_on) xbp_passes_present();
    if (g_xbp_pack_armed) xbp_pack_swap(g_xd.frames);
    s_scanout.valid = 0;
    if (s_ok && g_gfx.draw_rtv) {
        XBP_DRAW_TIME(1);
        gfx_lock();
        s_scanout.width = g_gfx.draw_w, s_scanout.height = g_gfx.draw_h;
        s_scanout.valid = !xbp_local.overlay && !xbp_local.screen_overlay;
        gfx_screen_rect(g_gfx.draw_w, g_gfx.draw_h, xbp_display.horplus ? 1 : g_gfx.wide_k,
                        xbp_display.horplus ? 1 : g_gfx.tall_k, s_scanout.rect);
        composite_frame(s_scanout.rect, 1);
        gfx_unlock();
        XBP_DRAW_TIME(0);
    }
    if (gfx_window_pending() && !gfx_open_window()) xbp_stop("d3d_host", "the base's window did not open", 0);
#ifndef XBP_GPU_REPLAY
    xbp_make_end();
    u64 present_start = 0;
    if (g_draw_split > 0) {
        gfx_lock();
        draw_split_game_done();
        gfx_unlock();
        present_start = draw_split_now();
    }
    if (xbp_net_catching_up()) gfx_pump_mine();
    else if (g_gfx.dev && !xbp_state_loading) present_show();
    if (present_start) {
        gfx_lock();
        draw_split_presented(present_start);
        gfx_unlock();
    }
#else
    if (g_gfx.dev) present_show();
#endif
    xbp_tex_new_frame();
}
#ifndef XBP_GPU_REPLAY
#include "xbp_rewind_gpu.h"
#endif
