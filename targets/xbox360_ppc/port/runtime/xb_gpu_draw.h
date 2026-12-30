#include "xb_gpu_shaders.h"
static HostShader *shader_for(const XbShader *s)
{
    size_t row = (size_t)(s - xb_shader_table);
    LARGE_INTEGER t0, t1, hz;
    int compiled;
    double ms;
    static double ms_all;   /* the time shaders made at a draw have taken: each one holds the frame it is first drawn in */
    if (row >= xb_shader_count) xb_stop("d3d_host", "a shader not in the converted table", s->addr);
    if (s_pre_event) {   /* non-blocking by default; set XB_SHADER_PRECREATE=wait to block frame 1 */
        static int waited;
        if (!waited && (waited = 1) != 0 && getenv("XB_SHADER_PRECREATE") && !strcmp(getenv("XB_SHADER_PRECREATE"), "wait")) {
            DWORD r; QueryPerformanceCounter(&t0);
            r = WaitForSingleObject(s_pre_event, 120000);
            QueryPerformanceCounter(&t1), QueryPerformanceFrequency(&hz);
            port_log("d3d host: the first draw (frame %u) waited %.0f ms for precreate%s\n", s_frames,
                     (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)hz.QuadPart, r == WAIT_OBJECT_0 ? "" : " (timed out)");
        }
    }
    if (s_shader_state[row] == 2) return &s_shader[row];
    if (InterlockedCompareExchange(&s_shader_state[row], 1, 0) != 0) {   /* a worker is making it now */
        while (s_shader_state[row] != 2) Sleep(0);
        return &s_shader[row];
    }
    port_log("d3d host: making shader %08x (%u bytes of HLSL, %u of bytecode)\n", s->addr, (unsigned)strlen(s->hlsl), s->code_len);   /* before, so one that never ends is named */
    QueryPerformanceCounter(&t0);
    make_host(&s_shader[row], s, &compiled);
    InterlockedExchange(&s_shader_state[row], 2);
    QueryPerformanceCounter(&t1), QueryPerformanceFrequency(&hz);
    ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)hz.QuadPart;
    ms_all += ms;
    s_shader_n++;
    if (s_frames) s_in_play++;
    port_log("d3d host: shader %08x %s in %.0f ms at frame %u%s (%.0f ms in %u shaders made at a draw, %u in play)\n", s->addr,
             compiled ? "converted from the offline HLSL and compiled" : "made from build-time bytecode", ms, s_frames, s_frames ? ", made in play" : "", ms_all, s_shader_n, s_in_play);
    return &s_shader[row];
}

#include "xb_gpu_render_state.h"
#include "xb_gpu_sampling.h"
#include "xb_gpu_readback.h"
/* nverts vertices drawn: nrows rows in vdata, each drawn once in order (idx 0), or drawn by nverts 32-bit indices idx into them (XB_VTX_UNIQUE; the
 * index buffer kept at ikeep as the vertex buffer at keep). A strip's cut index (all ones) is never one of them: rows are under 2^24 */
#include "xb_gpu_geometry.h"
#include "xb_gpu_projection.h"
#include "xb_gpu_bind.h"   /* draw_bind, draw_issue: a draw's constants, states and call, the play path or the old */
#include "xb_gpu_scrub.h"  /* needs GeometrySpan and draw_issue, also used by patch draws */
static void draw_colour_written(const XbShader *psd)
{
    if (psd && xb_edram_on())   /* XB_EDRAM: each target whose write mask lets a channel through is now the newest writer of its tiles */
        for (unsigned i = 0; i < 4; i++)
            if (s_target[i] && ((dev_words_on() ? s_dw[0] >> (4 * i) : xb_rs(212 + 4 * i)) & 15u)) xb_edram_written(s_target[i]);
}
#include "xb_gpu_memexport.h"
#include "xb_gpu_vpal.h"   /* XB_GPU_SKIN: bone palettes read by the vertex shader */
#include "xb_gpu_patch.h"
#ifdef XB_GAMMA_REINTERPRET
static void colour_view_transition(void);
#endif
#include "xb_gpu_ab.h"     /* XB_DRAW_AB: a draw made both ways and its pictures compared */

static void gpu_draw(unsigned prim, unsigned nverts, unsigned nattr, const float *vdata, void **keep, unsigned nrows, const u32 *idx, void **ikeep)
{
    const XbShader *vsd = xb_shader_find(s_vs_addr), *psd = xb_shader_find(s_ps_addr);
    HostShader *vs, *ps;
    GeometrySpan vb = {0}, ib = {0};
    unsigned i, stride = nattr * 16;
    int sf;
    gpu_init();
    {   /* XB_SKIP_PS=hex[,hex...] (bring-up): draws with those pixel shaders are left out on frames whose (frame / 20) is odd, so dumps show them with and without */
        static u32 skip[4], n_skip = ~0u;
        unsigned q;
        if (n_skip == ~0u) {
            const char *e = getenv("XB_SKIP_PS");
            char *end;
            for (n_skip = 0; e && *e && n_skip < 4; e = *end ? end + 1 : end) skip[n_skip++] = (u32)strtoul(e, &end, 16);
        }
        for (q = 0; q < n_skip; q++)
            if (s_ps_addr == skip[q] && ((xb_frame_number() / 20u) & 1u)) return;
    }
    if (!vsd) xb_stop("d3d_draw", "the bound vertex shader is not one of the converted containers", s_vs_addr);
    if (!vsd->memexport && !s_ps_addr && !xb_depth_on()) {   /* no pixel shader: a depth-only pass (first at frame 635). Depth off (no XB_DEPTH) it changes nothing */
        static unsigned n;
        if (!n++) port_log("d3d draw with no pixel shader (%u so far): a depth-only pass, which changes nothing while the host keeps depth off\n", n);
        s_draws++, s_draws_nothing++;
        xb_fcap_draw(prim, nverts, nattr, "no pixel shader and host depth off: changes nothing");
        return;
    }
    if (!vsd->memexport && !s_ps_addr && !depth_test_active()) {   /* XB_DEPTH=1, no pixel shader and z off: nothing it could change */
        static unsigned n;
        if (!n++) port_log("d3d draw with no pixel shader and z off (%u so far): skipped, it changes nothing\n", n);
        s_draws++, s_draws_nothing++;
        xb_fcap_draw(prim, nverts, nattr, "no pixel shader and z off: changes nothing");
        return;
    }
    if (!s_ps_addr) {   /* XB_DEPTH=1: drawn with no pixel shader, depth only, colour writes masked (no_colour_blend) */
        static unsigned n;
        if (!n) { n = 1; port_log("d3d draw with no pixel shader: drawn as a depth-only pass (logged once)\n"); }
        psd = 0;
    } else if (!psd) xb_stop("d3d_draw", "the bound pixel shader is not one of the converted containers", s_ps_addr);
    if (!vsd->hlsl) xb_stop("d3d_draw", "the vertex shader has an opcode the converter cannot do (shaders.json names it)", s_vs_addr);
    if (psd && !psd->hlsl) xb_stop("d3d_draw", "the pixel shader has an opcode the converter cannot do (shaders.json names it)", s_ps_addr);
#ifdef XB_VPAL
    const unsigned fetches = s_vp_on ? s_vpd.info->n_prim : vsd->n_inputs;
#else
    const unsigned fetches = vsd->n_inputs;
#endif
    if (fetches != nattr) xb_stop("d3d_draw", "the declaration has a different number of elements than the shader fetches", nattr);
    if (prim == 8 && !vsd->gs_rect) xb_stop("d3d_draw", "no rectangle-list geometry shader for this vertex shader", s_vs_addr);
#ifdef XB_MOVIE_PS
    if (psd && psd->addr == XB_MOVIE_PS) xb_flow_movie_picture();
    if (psd && psd->addr == XB_MOVIE_PS && getenv("XB_MOVIES") && getenv("XB_MOVIES")[0] == '0') {   /* xb_game.h: XB_MOVIES=0 draws it black */
        static const float black[4] = {0, 0, 0, 1};
        static int said;
        if (!said++) port_log("d3d movie frame (pixel shader %08x) drawn black, as XB_MOVIES=0 asks\n", psd->addr);
        bind_targets();
        xb_gpu_clear(0x10, black, 0, 0);
        xb_fcap_draw(prim, nverts, nattr, "movie frame drawn black (XB_MOVIES=0)");
        s_draws++;
        return;
    }
#endif
#ifdef XB_VPAL
    vs = s_vp_on ? vpal_host(vsd) : shader_for(vsd);
#else
    vs = shader_for(vsd);
#endif
    ps = psd ? shader_for(psd) : 0;
    if (nattr) {
        vb = draw_vertex_geometry(vs, nattr, nrows, vdata, keep);
        if (!vb.buffer) { s_draws++; xb_fcap_draw(prim, nverts, nattr, "no host vertex buffer"); return; }
    }
    if (idx) {
        ib = geometry_upload(&s_index_ring, idx, 4u * nverts, ikeep);
        if (!ib.buffer) {
            geometry_done(vb);
            s_draws++; xb_fcap_draw(prim, nverts, nattr, "no host index buffer"); return;
        }
    }
    const ProjectionInput input = {vdata, idx, nverts, nrows};
#ifdef XB_GAMMA_REINTERPRET
    if (psd) colour_view_transition();
#endif
#ifdef XB_SHADOW_PACK_VS
    if (psd) shadow_fetch();
#endif
    sf = draw_bind(0, vs, ps, psd, vb, stride, prim, &input);   /* constants and states (xb_gpu_bind.h) */
#ifdef XB_VPAL
    if (s_vp_on && !vpal_bind()) {
        static unsigned n;
        if (n++ < 8u) port_log("d3d draw left: its bone palettes could not be sent (vs %08x, %u so far)\n", s_vs_addr, n);
        geometry_done(vb), geometry_done(ib);
        s_draws++; xb_fcap_draw(prim, nverts, nattr, "bone palettes not sent"); return;
    }
#endif
    if (zlog_frame()) {
        XbHostTex *dz = depth_tex();
        port_log("zdraw %u: vs %08x ps %08x prim %u verts %u, z %u func %u write %u, cull %x, blend %u, vp %g,%g %gx%g z %g..%g, target %ux%u, depth %ux%u%s\n",
                 xb_frame_number(), s_vs_addr, s_ps_addr, prim, nverts, xb_rs(40), xb_rs(44), xb_rs(48), xb_rs(56), xb_rs(60), (double)s_vp.x, (double)s_vp.y,
                 (double)s_vp.w, (double)s_vp.h, (double)s_vp.zmin, (double)s_vp.zmax, s_target[0] ? s_target[0]->w : 0, s_target[0] ? s_target[0]->h : 0,
                 dz ? dz->w : 0, dz ? dz->h : 0, xb_depth_on() ? ", depth on" : "");
    }
    {   /* XB_DIAG_VS=hex: the render states 40..108 and every other one not 0, and sampler 0's states 0..44 of the first draws of that vertex shader from frame 150 (bring-up) */
        static u32 diag = ~0u;
        static unsigned said[4];
        static u32 ps_of[4];
        unsigned q;
        if (diag == ~0u) {
            const char *e = getenv("XB_DIAG_VS");
            diag = e ? (u32)strtoul(e, 0, 16) : 0;
        }
        {   /* XB_DIAG_TEX=WxH: the first 16 shader pairs that draw with a texture 0 of that size from frame 150, once each */
            static unsigned tw = ~0u, th, n_pair;
            static u32 pair[16][2];
            unsigned z;
            if (tw == ~0u) {
                const char *e = getenv("XB_DIAG_TEX");
                tw = e ? (unsigned)atoi(e) : 0, th = e && strchr(e, 'x') ? (unsigned)atoi(strchr(e, 'x') + 1) : 0;
            }
            if (tw && n_pair < 16 && s_tex[0] && s_tex[0]->w == tw && s_tex[0]->h == th && xb_frame_number() >= 150) {
                for (z = 0; z < n_pair && !(pair[z][0] == s_vs_addr && pair[z][1] == s_ps_addr); z++) {}
                if (z == n_pair) {
                    pair[n_pair][0] = s_vs_addr, pair[n_pair++][1] = s_ps_addr;
                    port_log("diag texture %ux%u drawn at frame %u by vs %08x ps %08x, prim %u verts %u; blend %u %u %u, alpha test %u ref %u func %u, z %u %u write %u\n", tw, th,
                             xb_frame_number(), s_vs_addr, s_ps_addr, prim, nverts, xb_rs(60), xb_rs(72), xb_rs(76), xb_rs(96), xb_rs(100), xb_rs(104), xb_rs(40), xb_rs(44), xb_rs(48));
                }
            }
        }
        for (q = 0; q < 4 && ps_of[q] && ps_of[q] != s_ps_addr; q++) {}   /* the first 3 draws of each of 4 pixel shaders */
        if (diag && s_vs_addr == diag && xb_frame_number() >= 150 && q < 4 && said[q] < 3) {
            char rs[1700], ss[300];
            int at = 0, as = 0;
            ps_of[q] = s_ps_addr, said[q]++;
            for (i = 0; i < XB_RS_COUNT * 4u; i += 4)
                if (xb_rs(i) || (i >= 40 && i <= 108)) at += sprintf_s(rs + at, sizeof rs - at, " %u:%x", i, xb_rs(i));
            for (i = 0; i <= 44; i += 4) as += sprintf_s(ss + as, sizeof ss - as, " %u:%x", i, xb_ss(0, i));
            port_log("diag draw %u: vs %08x ps %08x prim %u verts %u, texture 0 %ux%u | render states%s | sampler 0%s\n", xb_frame_number(), s_vs_addr, s_ps_addr, prim, nverts,
                     s_tex[0] ? s_tex[0]->w : 0, s_tex[0] ? s_tex[0]->h : 0, rs, ss);
        }
    }
    ps_inputs_diag();
    region_before();
    if (s_resize_check > 0) {   /* XB_RESIZE_AT: what the device really holds at the draw, against what the kit bound */
        D3D11_VIEWPORT a[4];
        UINT n = 4;
        D3D11_RECT sc[4];
        UINT nsc = 4;
        ID3D11RenderTargetView *r = 0;
        ID3D11Resource *res = 0;
        D3D11_TEXTURE2D_DESC td;
        memset(a, 0, sizeof a), memset(&td, 0, sizeof td), memset(sc, 0, sizeof sc);
        ID3D11DeviceContext_RSGetViewports(s_ctx, &n, a);
        ID3D11DeviceContext_RSGetScissorRects(s_ctx, &nsc, sc);
        ID3D11DeviceContext_OMGetRenderTargets(s_ctx, 1, &r, 0);
        if (r) {
            ID3D11RenderTargetView_GetResource(r, &res);
            if (res) ID3D11Texture2D_GetDesc((ID3D11Texture2D *)res, &td), ID3D11Resource_Release(res);
            ID3D11RenderTargetView_Release(r);
        }
        s_resize_check--;
        port_log("resize check: frame %u vs %08x ps %08x prim %u verts %u stride %u: device viewports %u, first %g %g %gx%g; device target %ux%u; kit viewport %g %g %gx%g scale %g, kit target %ux%u; scissor %ld %ld %ld %ld; game size %ux%u; render state 304 %x\n",
                 s_frames, s_vs_addr, s_ps_addr, prim, nverts, stride, n, (double)a[0].TopLeftX, (double)a[0].TopLeftY, (double)a[0].Width, (double)a[0].Height, td.Width, td.Height,
                 (double)s_vp.x, (double)s_vp.y, (double)s_vp.w, (double)s_vp.h, (double)s_scale, s_target[0] ? s_target[0]->w : 0, s_target[0] ? s_target[0]->h : 0,
                 (long)sc[0].left, (long)sc[0].top, (long)sc[0].right, (long)sc[0].bottom, s_game_w, s_game_h, xb_rs(304));
    }
    if (idx && g_fcap_on) {   /* XB_FCAP_DRAWS: each entry's row, as a draw of rows in order records them */
        float *e = (float *)malloc((size_t)nverts * stride + 16);
        if (e)
            for (i = 0; i < nverts; i++) memcpy(e + (size_t)i * nattr * 4u, vdata + (size_t)idx[i] * nattr * 4u, stride);
        fcap_draw_data(e ? nverts : 0, nattr, e ? e : vdata);
        free(e);
    } else
        fcap_draw_data(nverts, nattr, vdata);   /* XB_FCAP_DRAWS: before its record takes the number */
    xb_fcap_draw(prim, nverts, nattr, 0);
    if (vsd->memexport) memexport_draw(sf, ib, nverts, idx, nrows);
    else {
        xb_scrub_draw(prim, nverts, psd, ib, sf);
        if (ab_pick()) ab_issue(sf, vs, ps, psd, vb, stride, prim, ib, &input);   /* XB_DRAW_AB */
        else draw_issue(sf, 0, ib, nverts);
    }
    fcap_draw_after();
    region_after(prim, nverts);
    geometry_done(vb);
    geometry_done(ib);
    if (s_ps_diag_out) s_ps_diag_out = 0, ps_output_diag();
    draw_colour_written(psd);
    s_draws++;
}

void xb_gpu_draw_kept(unsigned prim, unsigned nverts, unsigned nattr, const float *vdata, void **keep) { gpu_draw(prim, nverts, nattr, vdata, keep, nverts, 0, 0); }
void xb_gpu_draw_indexed(unsigned prim, unsigned nrows, unsigned nattr, const float *vdata, unsigned nidx, const u32 *idx, void **keep, void **ikeep)
{
    gpu_draw(prim, nidx, nattr, vdata, keep, nrows, idx, ikeep);
}
void xb_gpu_draw(unsigned prim, unsigned nverts, unsigned nattr, const float *vdata) { xb_gpu_draw_kept(prim, nverts, nattr, vdata, 0); }
void xb_gpu_buffer_free(void *vb) { if (vb) ID3D11Buffer_Release((ID3D11Buffer *)vb); }

/* The draw the bound shaders and states would make changes nothing: no pixel shader, and z off or the host's depth off (the two cases xb_gpu_draw_kept
 * leaves too, after its caller has read, hashed and converted the vertices). Counted as a draw. Too Human's menu: about 300 of a frame's 870 */
int xb_gpu_draw_nothing(void)
{
    const XbShader *vs;
    if (s_ps_addr || !xb_draw_fast()) return 0;
    vs = xb_shader_find(s_vs_addr);
    if (vs && vs->memexport) return 0;
    if (xb_depth_on() && depth_test_active()) return 0;
    s_draws++, s_draws_nothing++;
    xb_fcap_skip("no pixel shader, z off: changes nothing (left before its vertices are read)", s_vs_addr, s_ps_addr);
    return 1;
}

#include "xb_gpu_resolve.h"
#ifdef XB_GAMMA_REINTERPRET
#include "xb_gpu_gamma_view.h"
#endif

/* Show the game's frame: the first bound target, letterboxed in the output, never stretched. */
void xb_gpu_present(XbHostTex *src)
{
    D3D11_VIEWPORT vp;
    float clear[4] = {0, 0, 0, 1};
    float ar = (float)s_game_w / (float)s_game_h, w, h;
    ID3D11ShaderResourceView *srv;
    gpu_init();
    ring_frame();   /* XB_RING_LARGE */
#ifdef XB_VPAL
    vpal_frame_log();
#endif
    xb_gpu_filter_reset();   /* XB_SET_FILTER: showing the frame (and the base's window) binds states of its own */
    window_prepare_frame();
    xb_flow_frame();
    fcap_present(src);
    if (!src || !src->srv) {
        return;
    }
    w = (float)g_gfx.frame_w;
#ifdef XB_COMPOSITE_ASPECT
    /* A non-square-pixel display resolve has a known display shape. Fit
     * the final composite in the cleared viewport, including fades and FMV. */
    ar = XB_COMPOSITE_ASPECT;
#else
    if (xb_display.aspect) ar = w / (float)g_gfx.frame_h;
#endif
    h = w / ar;
    if (h > (float)g_gfx.frame_h) {
        h = (float)g_gfx.frame_h;
        w = h * ar;
    }
    vp.TopLeftX = ((float)g_gfx.frame_w - w) * 0.5f;
    vp.TopLeftY = ((float)g_gfx.frame_h - h) * 0.5f;
    vp.Width = w;
    vp.Height = h;
    vp.MinDepth = 0;
    vp.MaxDepth = 1;
    if (s_resize_trace > 0) {
        s_resize_trace--;
        port_log("resize trace: frame %u shown from a %ux%u texture into the %ux%u frame (output %ux%u), viewport %g %g %gx%g\n", s_frames, src->w, src->h, g_gfx.frame_w, g_gfx.frame_h, g_gfx.out_w, g_gfx.out_h,
                 (double)vp.TopLeftX, (double)vp.TopLeftY, (double)vp.Width, (double)vp.Height);
    }
    ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 1, &g_gfx.frame_rtv, 0);
    ID3D11DeviceContext_ClearRenderTargetView(s_ctx, g_gfx.frame_rtv, clear);
    ID3D11DeviceContext_RSSetViewports(s_ctx, 1, &vp);
    ID3D11DeviceContext_RSSetState(s_ctx, s_raster), ID3D11DeviceContext_OMSetBlendState(s_ctx, 0, 0, 0xffffffffu);   /* every channel, unblended: the frame's last draw left its blend and write mask bound (XBR2 replay, 2026-12-11) */
    srv = src->srv;
    ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &srv);
    ID3D11DeviceContext_PSSetSamplers(s_ctx, 0, 1, &s_sampler);
    ID3D11DeviceContext_IASetPrimitiveTopology(s_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_IASetInputLayout(s_ctx, 0);
    ID3D11DeviceContext_VSSetShader(s_ctx, s_blit_vs, 0, 0);
    ID3D11DeviceContext_GSSetShader(s_ctx, 0, 0, 0);
    if (s_ramp_on && s_ramp_ps) {   /* the display's gamma ramp (xb_gpu_gamma_ramp) */
        D3D11_MAPPED_SUBRESOURCE m;
        if (s_ramp_dirty && SUCCEEDED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)s_ramp_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            memcpy(m.pData, s_ramp, sizeof s_ramp);
            ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)s_ramp_cb, 0);
            s_ramp_dirty = 0;
        }
        ID3D11DeviceContext_PSSetConstantBuffers(s_ctx, 4, 1, &s_ramp_cb);
        ID3D11DeviceContext_PSSetShader(s_ctx, s_ramp_ps, 0, 0);
    } else {
        ID3D11DeviceContext_PSSetShader(s_ctx, s_blit_ps, 0, 0);
    }
    ID3D11DeviceContext_Draw(s_ctx, 3, 0);
    srv = 0;
    ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &srv);
    xb_scrub_present(&vp);
    window_show_frame();
    window_frame_shown();
    s_frames++, s_draws_last = s_draws - s_draws0, s_draws0 = s_draws;
    {   /* every 5 s: the game's frames a second, the draws of a frame and the longest time between two frames (the numbers a headless run has no "gfx:" line for) */
        static LARGE_INTEGER was, last;
        static unsigned f_was, d_was, n_was, u_was;
        static double longest;
        LARGE_INTEGER now, hz;
        QueryPerformanceCounter(&now), QueryPerformanceFrequency(&hz);
        if (last.QuadPart && (double)(now.QuadPart - last.QuadPart) * 1000.0 / (double)hz.QuadPart > longest) longest = (double)(now.QuadPart - last.QuadPart) * 1000.0 / (double)hz.QuadPart;
        last = now;
        if (!was.QuadPart) was = now, f_was = s_frames, d_was = s_draws, n_was = s_draws_nothing, u_was = s_up_verts;
        else if (now.QuadPart - was.QuadPart >= 5 * hz.QuadPart && s_frames > f_was) {
            double sec = (double)(now.QuadPart - was.QuadPart) / (double)hz.QuadPart;
            port_log("d3d frames: %.1f a second over %.1f s to frame %u, %u draws a frame (%u of them change nothing and are left), %u vertices uploaded a frame, longest frame %.1f ms, draw shortcuts %s\n",
                     (s_frames - f_was) / sec, sec, s_frames, (s_draws - d_was) / (s_frames - f_was), (s_draws_nothing - n_was) / (s_frames - f_was), (s_up_verts - u_was) / (s_frames - f_was), longest, xb_draw_fast() ? "on" : "off (XB_DRAW_FAST=0)");
            was = now, f_was = s_frames, d_was = s_draws, n_was = s_draws_nothing, u_was = s_up_verts, longest = 0;
        }
    }
}
