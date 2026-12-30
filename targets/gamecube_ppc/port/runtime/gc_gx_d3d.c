/* The host's side of GX draws, on the base's Direct3D 11 device (port/base/present.h owns the device, the swap chain
 * and the window). Each draw's vertices are read (gc_gx_vtx.c) and put through CPU or vertex-shader XF, its
 * primitives turned into a triangle list in a ring vertex buffer, and drawn into the EFB (gc_gx_dev.h) with:
 *   - the viewport from XF 0x101a..0x101f less the scissor offset (BP 0x59), the scissor box (BP 0x20/0x21),
 *     face culling from GEN_MODE (BP 0x00);
 *   - the depth mode (BP 0x40), the blend mode (BP 0x41, destination alpha only when PE's format has it, BP 0x43),
 *     logic ops (all three in gc_gx_logic.c); BP 0x43 bit 6 (Z before texturing) draws with an early-depth shader, so
 *     a fragment the alpha test rejects still writes depth, as Flipper's does;
 *   - the TEV shader (gc_gx_tev.c) with each enabled stage's texture map bound (gc_gx_texcache.c).
 * Not done: line texture offsets, points, indirect textures, the bounding box, z-textures.
 *
 * Nearest existing: targets/xbox360_ppc/port/runtime/xb_gpu.c (Xbox 360 draws onto the same base device). */
#define COBJMACROS
#include <windows.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "gc_gx_fcap.h"
#include "base.h"
#include "gc_gx_display.h"
#include "gc_gx_pass.h"
#include "gc_gx_xf_gpu.h"

#define MAX_VTX 65536u

GxDev g_gxd;
static ID3D11VertexShader *s_vs;
static ID3D11InputLayout *s_il;
static ID3D11Buffer *s_vb, *s_cb;
static ID3D11RasterizerState *s_rs[3];
static ID3D11ShaderResourceView *s_white;
static ID3D11SamplerState *s_white_samp;
static u32 s_draws[8], s_skipped, s_frame_draws, s_triangles, s_vertices;
static u64 s_vertex_bytes, s_clipped;
static GxIn s_in[MAX_VTX];
static GxVtx s_out[MAX_VTX];

extern const char gx_blit_hlsl[];
static int make_buffer(UINT bytes, UINT bind, ID3D11Buffer **b)
{
    D3D11_BUFFER_DESC d;
    memset(&d, 0, sizeof d);
    d.ByteWidth = bytes, d.Usage = D3D11_USAGE_DYNAMIC, d.BindFlags = bind, d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return SUCCEEDED(ID3D11Device_CreateBuffer(g_gfx.dev, &d, NULL, b));
}

static int make_targets(void)
{
    D3D11_TEXTURE2D_DESC d = {0};
    D3D11_RENDER_TARGET_VIEW_DESC r = {DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_RTV_DIMENSION_TEXTURE2D, {{0}}};
    D3D11_SHADER_RESOURCE_VIEW_DESC s = {0};
    s.Format = DXGI_FORMAT_R8G8B8A8_UNORM, s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, s.Texture2D.MipLevels = 1;
    d.Width = GX_EFB_W, d.Height = GX_EFB_H, d.MipLevels = 1, d.ArraySize = 1, d.SampleDesc.Count = 1, d.Usage = D3D11_USAGE_DEFAULT;
    d.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS, d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_gxd.efb)) ||
        FAILED(ID3D11Device_CreateRenderTargetView(g_gfx.dev, (ID3D11Resource *)g_gxd.efb, &r, &g_gxd.efb_rtv)) ||
        FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)g_gxd.efb, &s, &g_gxd.efb_srv)))
        return 0;
    d.Format = DXGI_FORMAT_D24_UNORM_S8_UINT, d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    return SUCCEEDED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_gxd.depth)) &&
           SUCCEEDED(ID3D11Device_CreateDepthStencilView(g_gfx.dev, (ID3D11Resource *)g_gxd.depth, NULL, &g_gxd.dsv));
}

static int make_white(void)
{
    static const u32 white = 0xFFFFFFFFu;
    D3D11_TEXTURE2D_DESC d;
    D3D11_SUBRESOURCE_DATA sd = {&white, 4, 0};
    D3D11_SAMPLER_DESC sm;
    ID3D11Texture2D *t;
    memset(&d, 0, sizeof d);
    d.Width = d.Height = d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM, d.Usage = D3D11_USAGE_IMMUTABLE, d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, &sd, &t))) return 0;
    ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)t, NULL, &s_white);
    ID3D11Texture2D_Release(t);
    memset(&sm, 0, sizeof sm);
    sm.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR, sm.MaxLOD = D3D11_FLOAT32_MAX;
    sm.AddressU = sm.AddressV = sm.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    ID3D11Device_CreateSamplerState(g_gfx.dev, &sm, &s_white_samp);
    g_gxd.blit_samp = s_white_samp, g_gxd.white = s_white;
    return s_white && s_white_samp;
}

int gx_dev_ready(void)
{
    static const D3D11_CULL_MODE cull[] = {D3D11_CULL_NONE, D3D11_CULL_BACK, D3D11_CULL_FRONT};
    D3D11_RASTERIZER_DESC rd;
    if (g_gxd.ready || g_gxd.failed || !g_gfx.dev) return g_gxd.ready;
    g_gxd.failed = 1;
    int ok = make_targets() && gx_shader_init(&s_vs, &s_il); /* the logic ops' shaders come with a view of the EFB */
    memset(&rd, 0, sizeof rd);
    rd.MultisampleEnable = TRUE; /* shared triangle state also covers the multisampled display pass */
    rd.FillMode = D3D11_FILL_SOLID, rd.DepthClipEnable = TRUE, rd.ScissorEnable = TRUE;
    for (u32 i = 0; ok && i < sizeof cull / sizeof cull[0]; i++) {
        rd.CullMode = cull[i];
        ok = SUCCEEDED(ID3D11Device_CreateRasterizerState(g_gfx.dev, &rd, &s_rs[i]));
    }
    ok = ok && make_buffer(GX_RING_BYTES, D3D11_BIND_VERTEX_BUFFER, &s_vb) &&
         make_buffer(GX_TEV_CB_WORDS * 4u, D3D11_BIND_CONSTANT_BUFFER, &s_cb) && make_buffer(32, D3D11_BIND_CONSTANT_BUFFER, &g_gxd.blit_cb) &&
         make_white() && gfx_shaders(gx_blit_hlsl, "gx_blit", &g_gxd.blit_vs, &g_gxd.blit_ps);
    if (!ok) {
        port_log("gx: the device side could not be set up; draws are counted only\n");
        return 0;
    }
    gx_submit_init(s_vb, s_cb, s_il, s_vs);
    g_gxd.failed = 0, g_gxd.ready = 1;
    gx_display_begin();
    gx_efb_clear(1);
    port_log("gx: drawing on Direct3D 11 into a %ux%u EFB\n", GX_EFB_W, GX_EFB_H);
    return 1;
}

/* The viewport and scissor box in EFB pixels; flip: the viewport's own mirroring, done on the vertices */
static void view(D3D11_VIEWPORT *vp, D3D11_RECT *sc, int *flip_x, int *flip_y)
{
    f32 wd = gx_xf_f(0x101A), ht = gx_xf_f(0x101B), zr = gx_xf_f(0x101C), xo = gx_xf_f(0x101D), yo = gx_xf_f(0x101E), fz = gx_xf_f(0x101F);
    u32 so = g_gx.bp[0x59];
#ifdef GC_REPLAY_TESTS
    if (gx_replay_plant == 9) so = 0; /* plant: the scissor offset ignored */
#endif
    u32 ox = so ? (so & 0x3FFu) * 2u : 342u, oy = so ? (so >> 10 & 0x3FFu) * 2u : 342u, a = g_gx.bp[0x20], b = g_gx.bp[0x21];
    f32 lo = (fz - zr) / 16777215.0f, hi = fz / 16777215.0f;
    *flip_x = wd < 0.0f, *flip_y = ht > 0.0f;
    vp->Width = 2.0f * fabsf(wd), vp->Height = 2.0f * fabsf(ht);
    vp->TopLeftX = xo - fabsf(wd) - (f32)ox, vp->TopLeftY = yo - fabsf(ht) - (f32)oy;
    vp->MinDepth = lo < 0.0f ? 0.0f : lo > 1.0f ? 1.0f : lo, vp->MaxDepth = hi < 0.0f ? 0.0f : hi > 1.0f ? 1.0f : hi;
    if (vp->MinDepth > vp->MaxDepth) vp->MinDepth = vp->MaxDepth;
    sc->left = (LONG)(a >> 12 & 0x7FFu) - (LONG)ox, sc->top = (LONG)(a & 0x7FFu) - (LONG)oy;
    sc->right = (LONG)(b >> 12 & 0x7FFu) - (LONG)ox + 1, sc->bottom = (LONG)(b & 0x7FFu) - (LONG)oy + 1;
    if (sc->left < 0) sc->left = 0;
    if (sc->top < 0) sc->top = 0;
}

/* The draw's primitives as a triangle list of vertex numbers into idx; their count */
static u32 triangles(u32 prim, u32 n, u32 *idx)
{
    u32 k = 0;
    if (prim == GX_DRAW_LINES) return 6u * (n / 2u);
    if (prim == GX_DRAW_LINESTRIP) return n ? 6u * (n - 1u) : 0u;
    if (prim == GX_DRAW_QUADS || prim == GX_DRAW_QUADS2)
        for (u32 i = 0; i + 3 < n; i += 4) idx[k++] = i, idx[k++] = i + 1, idx[k++] = i + 2, idx[k++] = i, idx[k++] = i + 2, idx[k++] = i + 3;
    else if (prim == GX_DRAW_TRIANGLES)
        return n - n % 3u;
    else if (prim == GX_DRAW_TRISTRIP)
        for (u32 i = 0; i + 2 < n; i++) idx[k++] = i & 1u ? i + 1 : i, idx[k++] = i & 1u ? i : i + 1, idx[k++] = i + 2;
    else if (prim == GX_DRAW_TRIFAN)
        for (u32 i = 1; i + 1 < n; i++) idx[k++] = 0, idx[k++] = i, idx[k++] = i + 1;
    return k;
}

/* Resolve texture views once, so filters and CPU selectors see the same key. */
static u64 bind_textures(GxPipeline *state)
{
    u64 key = 0;
    state->rt = gx_logic_rtv && gx_logic_on(g_gx.bp[0x41]) ? gx_logic_rtv : g_gxd.efb_rtv;
    u32 stages = (g_gx.bp[0x00] >> 10 & 15u) + 1u, done = 0;
    for (u32 i = 0; i < 8; i++) state->srv[i] = s_white, state->smp[i] = s_white_samp;
    gx_tex_views = gx_tex_prec = gx_tex_solid = 0;
    if (gx_display_rt) memset(gx_display_maps, 0, sizeof gx_display_maps);
    for (u32 s = 0; s < stages; s++) {
        u32 tr = g_gx.bp[0x28u + s / 2u] >> (s & 1u ? 12 : 0), map = tr & 7u;
        ID3D11ShaderResourceView *v;
        if (!(tr >> 6 & 1u) || (done >> map & 1u)) continue;
        v = gx_tex_bind(map, &state->smp[map], !done && (gx_draw_skip_hook || gx_scene_hook) ? &key : NULL);
        done |= 1u << map;
        if (v) state->srv[map] = v;
        if (!state->smp[map]) state->smp[map] = s_white_samp;
    }
    return key;
}

/* 1 if the draw is to be drawn; 0 if it is outside the picture (clipped) and no add-on moves it */
static int bind(GxPipeline *state, u64 key, u32 cull, const GxVtx *vertices, u32 count, int clipped)
{
    u32 serial;
    /* Even a fully clipped draw can reinterpret a pending EFB texture.
     * Finish all texture lookups before eliding host pipeline work. */
    int hooked = gx_draw_skip_hook || gx_scene_hook;
    if (clipped && !hooked) return 0;
    if (gx_display_rt || hooked) gx_display_prepare(vertices, count, key);
    if (clipped && !gx_scene_edit) return 0; /* the add-ons have seen it */
    const u32 *words = gx_tev_words(&serial);
    state->blend = gx_blend_state(state->factor);
    state->depth = gx_depth_state();
#ifdef GC_REPLAY_TESTS
    if (gx_replay_plant == 2) cull = 0;
#endif
    state->raster = s_rs[cull];
    state->ps = gx_shader_pick(state->rt == gx_logic_rtv);
    gx_submit_bind(state, words, serial);
    return 1;
}

#ifndef GC_GPU_REPLAY
/* Keep every draw during recording,
 * draw, and with a display picture only when its projection is the EFB's or Hor+, which gx_outside knows */
static int may_cull(void)
{
    if (gx_recording()) return 0;
    if (!gx_display_rt && !gx_draw_skip_hook && !gx_scene_hook) return 1;
    return !scene_radar_active && (!gx_proj_hook || gx_proj_hook == gx_hor_plus);
}
#endif

/* GX line width is in sixths of an EFB pixel. Widen along the minor screen
 * axis, scaling each endpoint by its own clip W to keep width independent
 * of perspective. Two triangles per segment also keep strips independent
 * across adjacent batched draws. */
static void lines(GxVtx *out, u32 n, u32 step, const D3D11_VIEWPORT *vp)
{
    f32 width = (f32)(g_gx.bp[0x22] & 255u) / 6.0f;
    for (u32 i = 0; n; i += step, n -= 6u, out += 6) {
        GxVtx a = s_out[i], b = s_out[i + 1u];
        f32 wa = a.pos[3], wb = b.pos[3];
        f32 dx = (a.pos[0] * wb - b.pos[0] * wa) * vp->Width;
        f32 dy = (a.pos[1] * wb - b.pos[1] * wa) * vp->Height;
        u32 axis = fabsf(dx) >= fabsf(dy) ? 1u : 0u;
        f32 extent = axis ? vp->Height : vp->Width;
        f32 delta = extent > 0.0f ? width / extent : 0.0f;
        if (g_fcap_on) {
            gx_xf_snap(&a, vp->TopLeftX, vp->TopLeftY, vp->Width, vp->Height);
            gx_xf_snap(&b, vp->TopLeftX, vp->TopLeftY, vp->Width, vp->Height);
        }
        GxVtx c = b, d = a;
        a.pos[axis] -= delta * wa, b.pos[axis] -= delta * wb;
        c.pos[axis] += delta * wb, d.pos[axis] += delta * wa;
        out[0] = a, out[1] = b, out[2] = c;
        out[3] = a, out[4] = c, out[5] = d;
    }
}

static void expand(GxVtx *out, const u32 *idx, u32 n, const D3D11_VIEWPORT *vp, u32 prim)
{
    if (prim == GX_DRAW_LINES || prim == GX_DRAW_LINESTRIP) {
        lines(out, n, prim == GX_DRAW_LINES ? 2u : 1u, vp);
        return;
    }
    if (!g_fcap_on) {
        if (prim == GX_DRAW_TRIANGLES) memcpy(out, s_out, n * sizeof *out);
        else for (u32 i = 0; i < n; i++) out[i] = s_out[idx[i]];
        return;
    }
    for (u32 i = 0; i < n; i++) {
        GxVtx v = s_out[prim == GX_DRAW_TRIANGLES ? i : idx[i]]; /* capture retains XF's unsnapped positions */
        gx_xf_snap(&v, vp->TopLeftX, vp->TopLeftY, vp->Width, vp->Height);
        out[i] = v;
    }
}

#ifdef GC_XF_TEST
u64 gx_xf_test_draws;
#endif

void gx_draw(u32 prim, u32 vat, u32 count, const u8 *data, u32 bytes)
{
    static u32 idx[MAX_VTX * 3u];
    D3D11_VIEWPORT vp;
    D3D11_RECT sc;
    u32 n, cull = g_gx.bp[0x00] >> 14 & 3u;
    GxPipeline state;
    u64 key = 0;
    int fx, fy, prepared = 0;
    s_draws[(prim >> 3) & 7u]++;
    s_vertices += count;
    s_vertex_bytes += bytes;
    s_frame_draws++;
    if (cull == 3u && prim <= GX_DRAW_TRIFAN) {
        if (g_fcap_on) gx_fcap_skip(prim, count, "both faces culled", 1);
        return;
    }
    if (!gx_dev_ready() || count > MAX_VTX) {
        if (g_fcap_on) gx_fcap_skip(prim, count, "draw unavailable", 0);
        s_skipped++;
        return;
    }
    n = triangles(prim, count, idx);
    if (!n) {
        if (g_fcap_on) gx_fcap_skip(prim, count, prim > GX_DRAW_TRIFAN ? "unhandled GX primitive" : "incomplete primitive",
                                    prim <= GX_DRAW_TRIFAN);
        s_skipped++;
        return;
    }
    if (n > GX_RING_BYTES / sizeof(GxVtx)) {
        if (g_fcap_on) gx_fcap_skip(prim, count, "vertex buffer overflow", 0);
        s_skipped++;
        return;
    }
    if (prim == GX_DRAW_LINES || prim == GX_DRAW_LINESTRIP) cull = 0;
    gx_vtx_decode(vat, count, data, s_in);
    view(&vp, &sc, &fx, &fy);
#if !defined(GC_GPU_REPLAY) || defined(GC_XF_TEST)
    if (gx_xf_gpu && prim <= GX_DRAW_TRIFAN && !gx_display_needs_vertices(count, n) &&
        !g_fcap_on && !fcap_draw_sink && !scene_radar_active && !gx_trace_on() && !gx_recording() && gx_xf_supported()) {
        const u32 *indices = prim == GX_DRAW_TRIANGLES ? NULL : idx;
        gfx_lock();
        prepared = gx_draw_skip_hook || gx_scene_hook;
        if (prepared) key = bind_textures(&state);
        if (!prepared || !gx_hooks_need_cpu(prim, count, key)) {
            if (!prepared) key = bind_textures(&state); /* even for a draw outside the picture, as bind() says */
            if (gx_submit_batch_enabled && gx_xf_outside(s_in, count, &vp, &sc)) { s_clipped++; gfx_unlock(); return; }
            if (!gx_xf_pending) gx_submit_flush(); /* CPU draws with the same state come first */
            gx_xf_reserve(count, n);
            bind(&state, key, cull, NULL, count, 0);
            gx_submit_view(&vp, &sc);
            if (gx_xf_upload(s_in, count, indices, n, &vp, fx, fy)) {
                gx_xf_commit(&sc);
#ifdef GC_XF_TEST
                gx_xf_test_draws++;
#endif
                s_triangles += n / 3u;
                gfx_unlock();
                return;
            }
            prepared = 1; /* retain the resolved texture views for the CPU retry */
        }
    }
#endif
    for (u32 i = 0; i < count; i++) {
        gx_xf_vertex(&s_in[i], &s_out[i]);
        if (fx) s_out[i].pos[0] = -s_out[i].pos[0];
        if (fy) s_out[i].pos[1] = -s_out[i].pos[1];
    }
    if (gx_trace_on()) gx_trace_data = data, gx_trace_draw(prim, vat, count, s_in, s_out);
    /* A strip reuses each interior vertex up to three times. Snap once before expanding. */
    if (!g_fcap_on)
        for (u32 i = 0; i < count; i++) gx_xf_snap(&s_out[i], vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height);
    if (g_wide_check && gx_display_rt) gc_wide_check(s_out, count, vat); /* gc_wide_check.c */
    if (!prepared) {
        gfx_lock();
        key = bind_textures(&state);
    }
    if (gx_submit_batch_enabled && !g_fcap_on && !fcap_draw_sink && n <= GX_BATCH_VERTICES) {
        int clipped = 0;
#ifndef GC_GPU_REPLAY
        if (prim <= GX_DRAW_TRIFAN && may_cull()) clipped = gx_outside(s_out, count, &vp, &sc);
#endif
        if (!bind(&state, key, cull, s_out, count, clipped)) { s_clipped++; gfx_unlock(); return; }
        if (scene_radar_active) gx_radar(s_frame_draws, s_out, count, &vp, &sc);
        gx_submit_view(&vp, &sc);
        expand(gx_submit_batch(n), idx, n, &vp, prim);
        if (gx_display_rt) gx_display_batch(n);
        s_triangles += n / 3u;
    } else {
        gx_submit_flush();
        bind(&state, key, cull, s_out, count, 0); /* first: it can draw the pending display pass, which takes the ring too */
        GxVtx *mapped = gx_submit_map(n);
        if (mapped) {
            expand(mapped, idx, n, &vp, prim);
            gx_submit_unmap();
            if (scene_radar_active) gx_radar(s_frame_draws, s_out, count, &vp, &sc);
            gx_submit_view(&vp, &sc);
            gx_submit_draw(n);
            if (g_fcap_on || fcap_draw_sink) gx_fcap_draw(prim, count, s_out, &vp, &sc);
            if (gx_display_rt) {
                GxVtx *copy = NULL, *heap = NULL;
                if (prim == GX_DRAW_TRIANGLES && !g_fcap_on && !fcap_draw_sink) copy = s_out;
                if (!copy) copy = heap = (GxVtx *)malloc(n * sizeof *copy);
                if (copy) {
                    if (copy != s_out) expand(copy, idx, n, &vp, prim);
                    gx_xf_display(copy, copy, n);
                    gx_submit_display(copy, n, &vp, &sc);
                    free(heap);
                }
            }
            s_triangles += n / 3u;
        } else if (g_fcap_on) {
            gx_fcap_skip(prim, count, "vertex buffer map failed", 0);
        }
    }
    gfx_unlock();
}

u32 gx_frame_draws(int reset)
{
    u32 n = s_frame_draws;
    if (reset) s_frame_draws = 0;
    return n;
}

void gx_d3d_report(void)
{
    static const char *const prim[8] = {"quads", "quads2", "triangles", "tristrip", "trifan", "lines", "linestrip", "points"};
    char line[400];
    int n = sprintf_s(line, sizeof line, "gx draws: %u vertices, %llu vertex bytes, %u triangles drawn, %u draws not drawn;", s_vertices,
                      (unsigned long long)s_vertex_bytes, s_triangles, s_skipped);
    for (unsigned i = 0; i < 8; i++)
        if (s_draws[i]) n += sprintf_s(line + n, sizeof line - n, " %s %u", prim[i], s_draws[i]);
    port_log("%s\n", line);
    if (s_clipped) port_log("gx: %llu fully clipped draws omitted\n", (unsigned long long)s_clipped);
    gx_submit_report();
    gx_pass_report();
    gx_shader_report();
    gx_efb_report();
    gx_tex_report();
}
