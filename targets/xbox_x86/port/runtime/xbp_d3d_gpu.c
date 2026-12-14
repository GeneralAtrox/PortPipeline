/* D3D8's picture on the base's Direct3D 11 (xbp_d3d.h): the back buffer and its depth buffer are host targets at the
 * title's size. D3DDevice_Swap copies the back buffer into the base's frame and shows it. */
#include <windows.h>
#include <string.h>
#include "xbp_d3d.h"
#include "xbp_display.h"
#include "present.h"
#include "host.h"
#include "frame_capture.h"
#include "xbp_local.h"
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
static ID3D11Texture2D *s_ds;
static ID3D11ShaderResourceView *s_vb_srv;
static ID3D11DepthStencilView *s_dsv;
static ID3D11Buffer *s_vb, *s_ib, *s_cb;
static ID3D11VertexShader *s_vs, *s_bvs;
static ID3D11PixelShader *s_ps, *s_bps;
static ID3D11SamplerState *s_samp[3][3][3];
typedef struct DrawConstants {
    u32 misc[4];
    f32 tf[4], fog_color[4], fog_params[4], blend_alpha[4];
    u32 stages[4][8];
    u32 ps_words[XBP_PS_DEF_WORDS], bump[4][4];
    f32 ps_scale[4][4];
} DrawConstants;
static DrawConstants s_constants;
static int s_constants_valid;
static ID3D11RenderTargetView *s_bound_rtv;
static ID3D11DepthStencilView *s_bound_dsv;
static ID3D11ShaderResourceView *s_bound_srv[8];
static int s_draw_pipeline_bound;
static u32 s_vpos, s_ipos, s_w, s_h, s_no_overwrite;
static int s_ok;
static u32 s_width, s_height, s_samples;
#include "xbp_d3d_scale.h"
#include "xbp_d3d_targets.h"

static u32 s_bkey[NCACHE], s_rkey[NCACHE];
static ID3D11BlendState *s_bs[NCACHE];
static ID3D11DepthStencilState *s_dss[NCACHE];
static ID3D11RasterizerState *s_rs[NCACHE];

#include "xbp_d3d_pipeline.h"
#include "xbp_d3d_buffers.h"

int xbp_gpu_init(u32 w, u32 h)
{
    if (s_ok || !g_gfx.dev) return s_ok;
    xbp_pack_init();
    s_w = w, s_h = h;
    s_ok = make_buffers() && make_targets() && gfx_shaders(k_main, "xbp_d3d", &s_vs, &s_ps) &&
           gfx_shaders(k_blit, "xbp_blit", &s_bvs, &s_bps) && program_start();
    port_log("d3d: Direct3D 11 pipeline %s (%ux%u, ring writes %s)\n", s_ok ? "ready" : "NOT made", w, h,
             s_no_overwrite ? "without waits" : "discarding");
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

void xbp_gpu_clear(u32 flags, u32 argb, f32x z, u32 stencil)
{
    float col[4] = {((argb >> 16) & 255u) / 255.0f, ((argb >> 8) & 255u) / 255.0f, (argb & 255u) / 255.0f, (argb >> 24) / 255.0f};
    UINT ds = ((flags & 1u) ? D3D11_CLEAR_DEPTH : 0) | ((flags & 2u) ? D3D11_CLEAR_STENCIL : 0);
    ID3D11RenderTargetView *rtv;
    ID3D11DepthStencilView *dsv;
    if (g_fcap_on && s_ok) xbp_fcap_clear(flags, argb, z, stencil);
    if (!s_ok) return;
    gfx_lock();
    rtv = render_target(), dsv = depth_target();
    if (rtv && (flags & 0xF0u)) ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, rtv, col);
    if (dsv && ds) ID3D11DeviceContext_ClearDepthStencilView(g_gfx.ctx, dsv, ds, z < 0 ? 0 : z > 1 ? 1 : z, (UINT8)stencil);
    gfx_unlock();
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

static ID3D11RasterizerState *raster_state(void)
{
    u32 cull = g_xd.cull == 0x900u ? 1u : g_xd.cull == 0x901u ? 2u : 0, wire = g_xd.fill == 0x1B01u, key = cull | wire << 2;
    int i = slot(s_rkey, (void **)s_rs, key);
    D3D11_RASTERIZER_DESC d;
    if (i >= 0) return s_rs[i];
    i = -i - 1;
    if (s_rs[i]) ID3D11RasterizerState_Release(s_rs[i]), s_rs[i] = NULL;
    memset(&d, 0, sizeof d);
    d.FillMode = wire ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID, d.DepthClipEnable = TRUE;
    d.MultisampleEnable = s_samples > 1;
    d.CullMode = cull == 1u ? D3D11_CULL_FRONT : cull == 2u ? D3D11_CULL_BACK : D3D11_CULL_NONE;
    ID3D11Device_CreateRasterizerState(g_gfx.dev, &d, &s_rs[i]);
    return s_rs[i];
}

static void *map(ID3D11Buffer *b, u32 *pos, u32 n, u32 cap)
{
    D3D11_MAPPED_SUBRESOURCE m;
    D3D11_MAP how = D3D11_MAP_WRITE_NO_OVERWRITE;
    if (*pos + n > cap || !s_no_overwrite) *pos = 0, how = D3D11_MAP_WRITE_DISCARD;
    if (*pos == 0) how = D3D11_MAP_WRITE_DISCARD;
    if (FAILED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)b, 0, how, 0, &m))) return NULL;
    return m.pData;
}

static int update_constants(const u32 *program, u32 kind, u32 textures, XbpTexInfo tex[4])
{
    D3D11_MAPPED_SUBRESOURCE m;
    u32 tf = g_xd.tfactor, fog = g_xd.fog.color;
    DrawConstants vals = {
        {kind, (g_xd.simple[0] & 1u) ? g_xd.simple[0xF] & 7u : 7u, g_xd.simple[0x10] & 255u, textures},
        {((tf >> 16) & 255u) / 255.0f, ((tf >> 8) & 255u) / 255.0f, (tf & 255u) / 255.0f, (tf >> 24) / 255.0f},
        {(fog & 255u) / 255.0f, ((fog >> 8) & 255u) / 255.0f, ((fog >> 16) & 255u) / 255.0f, 0},
        {g_xd.fog.params[0], g_xd.fog.params[1], (f32)g_xd.fog.mode, (f32)g_xd.fog.enable},
        {(g_xd.simple[BLEND_COLOR] >> 24u) / 255.0f},
        {{0}}, {0}, {{0}}, {{0}}
    };
    /* Table modes use projected W for depth. The SDK supplies start/end
     * or density, while raw NV097 fog methods already carry coefficients. */
    const u32 *table = g_xd.table_fog;
    if (table[0] == 1u && table[1] - 1u < 3u) {
        memcpy(vals.fog_params, table + 2, 2 * sizeof(f32));
        if (table[1] != 3u) memcpy(vals.fog_params, table + 4, sizeof(f32));
        vals.fog_params[2] = (f32)table[1];
        vals.fog_params[3] = 2.0f;
    }
    if (program) {
        memcpy(vals.ps_words, program, sizeof vals.ps_words);
        for (u32 i = 0; i < 18u; i++) {
            u32 word = i < 16u ? 10u + i : 43u + (i - 16u);
            u32 mapping = program[57u + i / 8u] >> (4u * (i % 8u)) & 15u;
            if (mapping < 8u && (g_xd.ps_written & (1u << mapping))) vals.ps_words[word] = g_xd.ps_const[mapping];
        }
    }
    for (u32 stage = 0; stage < 4u; stage++) {
        const u32 *st = g_xd.tss[stage];
        u32 words[] = {st[12], st[14], st[15], st[13], st[16], st[18], st[19], (st[17] & 255u) | ((st[20] & 15u) << 8)};
        memcpy(vals.stages[stage], words, sizeof words);
        memcpy(vals.bump[stage], st + 22u, sizeof vals.bump[stage]);
        vals.ps_scale[stage][0] = tex[stage].w ? 1.0f / (f32)tex[stage].w : 1.0f;
        vals.ps_scale[stage][1] = tex[stage].h ? 1.0f / (f32)tex[stage].h : 1.0f;
        memcpy(vals.ps_scale[stage] + 2u, st + 26u, 2u * sizeof(u32));
    }
    if (s_constants_valid && !memcmp(&vals, &s_constants, sizeof vals)) return 1;
    if (FAILED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)s_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return 0;
    memcpy(m.pData, &vals, sizeof vals);
    ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)s_cb, 0);
    s_constants = vals;
    s_constants_valid = 1;
    return 1;
}

void xbp_gpu_draw(int topo, const XbpHv *v, u32 nv, const u32 *idx, u32 ni, int pre, const XbpVshBatch *job)
{
    static const D3D11_PRIMITIVE_TOPOLOGY tp[3] = {D3D11_PRIMITIVE_TOPOLOGY_POINTLIST, D3D11_PRIMITIVE_TOPOLOGY_LINELIST,
                                                   D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST};
    ID3D11DeviceContext *c = g_gfx.ctx;
    const u32 *program = xbp_ps_definition(g_xd.pshader);
    u32 textures = 0, slots = program ? 4u : 1u, depth_sample = 0;
    int composite = 0;
    ID3D11PixelShader *ps;
    ID3D11ShaderResourceView *srv[8] = {NULL}, *none[8] = {NULL};
    ID3D11RenderTargetView *rtv;
    ID3D11DepthStencilView *dsv;
    D3D11_VIEWPORT vp;
    XbpTexInfo ti[4] = {{0}};
    u8 *pv, *pi;
    u32 vbase, ibase;
    float factor[4];
    ID3D11SamplerState *samp[4] = {NULL};
    if (!s_ok || !ni || nv > RING_V || ni > RING_I) return;
    u32 kind = !program ? 0u : detail_blend(program) ? 2u : 1u;
    ps = draw_shader(program, kind);
    if (!ps) return;
    while (!program && slots < 4u && g_xd.tss[slots][12] > 1u) slots++;
    for (u32 i = 0; i < slots; i++) {
        u32 mode = program ? (program[54] >> (5u * i)) & 31u : 1u;
        if (mode != 1u && mode != 3u && mode != 6u && mode != 7u && mode != 9u && mode != 14u) continue;
        srv[i] = offscreen_srv(g_xd.tex[i], &composite);
        if (!srv[i] && (srv[i] = depth_srv(g_xd.tex[i])) != NULL) depth_sample = 1;
        if (!srv[i]) srv[i] = (ID3D11ShaderResourceView *)xbp_tex_srv(g_xd.tex[i], i);
        if (srv[i]) textures |= 1u << i;
        if (!srv[i] || !xbp_tex_info(g_xd.tex[i], &ti[i]) || ti[i].swizzled || ti[i].dxt) ti[i].w = ti[i].h = 0;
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
    if (!(rtv = render_target())) {
        ++g_xd.skipped_rt;
        gfx_unlock();
        return;
    }
    if (!(pv = (u8 *)map(s_vb, &s_vpos, nv, RING_V))) {
        gfx_unlock();
        return;
    }
    vbase = s_vpos;
    if (job) xbp_vsh_fill(job, (XbpHv *)pv + vbase, nv);
    else memcpy(pv + (size_t)vbase * sizeof(XbpHv), v, (size_t)nv * sizeof(XbpHv));
    int full = rtv == s_back.rtv || full_size(g_xd.rt);
    int wide = full && xbp_display.horplus && view_ratio() != 1 && nv;
    int scene = wide && perspective(v, nv, pre);
    if (scene) widen_projection((XbpHv *)pv + vbase, v, nv, pre);
    for (u32 i = 0; i < slots; i++) {
        samp[i] = sampler(g_xd.tss[i][0], g_xd.tss[i][1], g_xd.tss[i][5]);
        if (program || !ti[i].w) continue;
        XbpHv *o = (XbpHv *)pv + vbase;
        for (u32 k = 0; k < nv; k++) {
            f32x *uv = i ? o[k].uv_extra[i - 1u] : o[k].uv;
            uv[0] /= (f32x)ti[i].w;
            uv[1] /= (f32x)ti[i].h;
        }
    }
    ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)s_vb, 0);
    if (!(pi = (u8 *)map(s_ib, &s_ipos, ni, RING_I))) {
        gfx_unlock();
        return;
    }
    ibase = s_ipos;
    for (u32 k = 0; k < ni; k++) ((u32 *)pi)[ibase + k] = idx[k] + vbase;
    ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)s_ib, 0);
    s_vpos += nv, s_ipos += ni;
    if (!update_constants(program, kind, textures, ti)) {
        gfx_unlock();
        return;
    }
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
    if (full) scale_view(&vp);
    int fitted = wide && !scene && !composite && !covers_screen(v, nv, textures != 0);
    if (fitted) fit_ui(&vp);
    xbp_query_draw(full ? query_density(scene || fitted) : 1.0);
    dsv = depth_target();
    if (rtv != s_bound_rtv || dsv != s_bound_dsv) {
        ID3D11DeviceContext_PSSetShaderResources(c, 0, 8, none);
        ID3D11DeviceContext_OMSetRenderTargets(c, 1, &rtv, dsv);
        s_bound_rtv = rtv, s_bound_dsv = dsv;
        memset(s_bound_srv, 0, sizeof s_bound_srv);
    }
    blend_factor(factor);
    ID3D11DeviceContext_OMSetBlendState(c, blend_state(), factor, 0xFFFFFFFFu);
    ID3D11DeviceContext_OMSetDepthStencilState(c, depth_state(), g_xd.simple[0x1A] & 255u);
    ID3D11DeviceContext_RSSetState(c, raster_state());
    ID3D11DeviceContext_RSSetViewports(c, 1, &vp);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, tp[topo]);
    if (!s_draw_pipeline_bound) {
        ID3D11DeviceContext_IASetInputLayout(c, NULL);
        ID3D11DeviceContext_IASetIndexBuffer(c, s_ib, DXGI_FORMAT_R32_UINT, 0);
        ID3D11DeviceContext_VSSetShader(c, s_vs, NULL, 0);
        ID3D11DeviceContext_VSSetShaderResources(c, 1, 1, &s_vb_srv);
        ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 1, &s_cb);
        ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 1, &s_cb);
        s_draw_pipeline_bound = 1;
    }
    ID3D11DeviceContext_PSSetShader(c, ps, NULL, 0);
    if (memcmp(srv, s_bound_srv, sizeof srv)) {
        ID3D11DeviceContext_PSSetShaderResources(c, 0, 8, srv);
        memcpy(s_bound_srv, srv, sizeof srv);
    }
    ID3D11DeviceContext_PSSetSamplers(c, 0, slots, samp);
    ID3D11DeviceContext_DrawIndexed(c, ni, ibase, 0);
    gfx_unlock();
}

void xbp_gpu_present(void)
{
    static const float black[4] = {0, 0, 0, 1};
    ID3D11DeviceContext *c = g_gfx.ctx;
    ID3D11ShaderResourceView *none[8] = {NULL};
    D3D11_VIEWPORT vp;
    u32 r[4];
    if (g_fcap_on) xbp_fcap_present();
    if (g_xbp_pack_armed) xbp_pack_swap(g_xd.frames);
    if (s_ok && g_gfx.draw_rtv) {
        gfx_lock();
        ID3D11DeviceContext_ClearRenderTargetView(c, g_gfx.draw_rtv, black);
        resolve_color(&s_back);
        gfx_screen_rect(g_gfx.draw_w, g_gfx.draw_h, xbp_display.horplus ? 1 : g_gfx.wide_k,
                        xbp_display.horplus ? 1 : g_gfx.tall_k, r);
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
        if (xbp_local.blit) xbp_local.blit();
        ID3D11DeviceContext_Draw(c, 3, 0);
        draw_overlay(r);
        ID3D11DeviceContext_PSSetShaderResources(c, 0, 8, none);
        s_bound_rtv = NULL, s_bound_dsv = NULL;
        memset(s_bound_srv, 0, sizeof s_bound_srv);
        s_draw_pipeline_bound = 0;
        gfx_resolve();
        if (xbp_local.overlay) xbp_local.overlay();
        gfx_unlock();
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
#include "xbp_rewind_gpu.h"
