/* --xbox-gpu-vertex (xbp_d3d_gv.h), the GPU side, included by xbp_d3d_gpu.c: the draw's raw vertices go into a byte
 * ring, its record and the program constants into a constant ring (D3D11.1 offsets), and its vertex shader draws them.
 * Needs double-precision shader ops (exact division and roots) and rings that never wait; otherwise the CPU path. */
#include <d3d11_1.h>
#include "xbp_d3d_gv.h"
#include "xbp_d3d_gv_hlsl.h"
#include "xbp_d3d_gv_check.h"
XbpGvDraw *g_xbp_gv;
static ID3D11Buffer *s_gv_tab;
static ID3D11VertexShader *s_vs_bound;
#define GV_TAB 68864u /* v/255; s16/32767; s11/1023; s10/511: the CPU's float quotients */
static int s_gv_state, s_gv_bound;
static ID3D11DeviceContext1 *s_ctx1; /* constant buffer offsets (D3D11.1) */

#include "xbp_d3d_gv_cache.h"

void *xbp_gv_request(const char *body, int fixed)
{
    const char *head = fixed ? k_gv_full : k_gv_head;
    const char *parts[5] = {k_main, head, k_gv_funcs, body, fixed ? k_gv_fixed_main : ""};
    size_t n = 0, len[5];
    for (u32 i = 0; i < 5u; i++) n += len[i] = strlen(parts[i]);
    char *src = (char *)malloc(n + 1u), *at = src;
    if (!src) return free(src), NULL;
    for (u32 i = 0; i < 5u; i++) memcpy(at, parts[i], len[i]), at += len[i];
    *at = 0;
    char dump[MAX_PATH];
    static u32 dumped;
    if (GetEnvironmentVariableA("XBP_GV_DUMP", dump, MAX_PATH - 16u)) { /* measurement only: the compiled source */
        char name[MAX_PATH + 16];
        sprintf_s(name, sizeof name, "%s\\gv%u.hlsl", dump, dumped++);
        FILE *f = NULL;
        if (!fopen_s(&f, name, "wb") && f) fwrite(src, 1, n, f), fclose(f);
    }
    return gv_cache_request(src, n);
}

void *xbp_gv_vs(void *shader, int *pending)
{
    GvShader *e = (GvShader *)shader;
    LONG state = e ? ReadAcquire(&e->state) : -1;
    *pending = state == 0;
    if (state != 1) return xl_count(XL_GV_CPU), NULL; /* this draw takes the CPU vertex path */
    if (e->readback) {
        gv_check_made(e->vs, e->readback, e->bytes);
        free(e->readback);
        e->readback = NULL;
    }
    return e->vs;
}

static int gv_buffer(UINT bytes, UINT bind, UINT misc, ID3D11Buffer **b)
{
    D3D11_BUFFER_DESC d = {0};
    d.ByteWidth = bytes, d.Usage = D3D11_USAGE_DYNAMIC, d.BindFlags = bind, d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE, d.MiscFlags = misc;
    u64 xt = xl_begin();
    HRESULT hr = ID3D11Device_CreateBuffer(g_gfx.dev, &d, NULL, b);
    xl_end(XL_BUFFER, xt);
    return SUCCEEDED(hr);
}

#include "xbp_d3d_gv_ring.h"

static int gv_table(void)
{
    static float tab[GV_TAB];
    D3D11_BUFFER_DESC d = {0};
    D3D11_SUBRESOURCE_DATA init = {tab, 0, 0};
    D3D11_SHADER_RESOURCE_VIEW_DESC v = {0};
    for (int i = 0; i < 256; i++) tab[i] = (float)i / 255.0f;
    for (int i = -32768; i < 32768; i++) tab[256 + 32768 + i] = (float)i / 32767.0f;
    for (int i = -1024; i < 1024; i++) tab[65792 + 1024 + i] = (float)i / 1023.0f;
    for (int i = -512; i < 512; i++) tab[67840 + 512 + i] = (float)i / 511.0f;
    d.ByteWidth = sizeof tab, d.Usage = D3D11_USAGE_IMMUTABLE, d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    v.Format = DXGI_FORMAT_R32_FLOAT, v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, v.Buffer.NumElements = GV_TAB;
    return SUCCEEDED(ID3D11Device_CreateBuffer(g_gfx.dev, &d, &init, &s_gv_tab)) &&
           SUCCEEDED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)s_gv_tab, &v, &s_gv_srv[1]));
}

#ifndef XBP_GPU_REPLAY
#include "console.h"
#endif
int xbp_gv_live = -1; /* xbp_readout.h: the C key's choice, from a tick boundary; -1 the command line's */
int xbp_gv_on(void)
{
    static int on = -1;
    if (xbp_gv_live >= 0) return xbp_gv_live;
    if (on < 0) on = xbp_gv_default();
    return on;
}

/* The start's choice: --xbox-gpu-vertex on|off; else in a play run (real clock, a window, not scripted) the menu's
 * Display > GPU vertex path (saved; XBOX_GPU_VERTEX_DEFAULT until picked); else off: checks and goldens run without it. */
int xbp_gv_default(void)
{
    static int on = -1;
    if (on < 0) {
        int argc;
        char *const *argv = host_args(&argc);
#ifndef XBP_GPU_REPLAY
        int play = !host_fixed_clock() && !g_gfx.headless && !input_scripted();
        /* A windowed lockstep check or session replay can use the real clock. */
        for (int i = 1; play && i < argc; i++)
            if (!strncmp(argv[i], "--lockstep", 10) || !strcmp(argv[i], "--replay")) play = 0;
        on = play && port_option("gpu-vertex") == 1;
#else
        on = 0;
#endif
        for (int i = 1; i + 1 < argc; i++)
            if (!strcmp(argv[i], "--xbox-gpu-vertex")) on = !strcmp(argv[i + 1], "on");
    }
    return on;
}

int xbp_gv_ready(void)
{
    D3D11_FEATURE_DATA_DOUBLES dbl = {0};
    if (s_gv_state) return s_gv_state > 0;
    if (!s_ok) return 0;
    s_gv_state = -1;
    ID3D11Device_CheckFeatureSupport(g_gfx.dev, D3D11_FEATURE_DOUBLES, &dbl, sizeof dbl);
    D3D11_FEATURE_DATA_D3D11_OPTIONS o = {0};
    ID3D11Device_CheckFeatureSupport(g_gfx.dev, D3D11_FEATURE_D3D11_OPTIONS, &o, sizeof o);
    if (o.ConstantBufferOffsetting && o.MapNoOverwriteOnDynamicConstantBuffer)
        ID3D11DeviceContext_QueryInterface(g_gfx.ctx, &IID_ID3D11DeviceContext1, (void **)&s_ctx1);
    if (!s_compile || !s_no_overwrite || !s_ctx1 || !dbl.DoublePrecisionFloatShaderOps) {
        port_log("d3d: GPU vertex stage unavailable (compiler %d, ring writes %d, offsets %d, doubles %d): CPU path\n",
                 s_compile != NULL, s_no_overwrite, s_ctx1 != NULL, dbl.DoublePrecisionFloatShaderOps);
        return 0;
    }
    ULONGLONG t = GetTickCount64();
    if (!gv_rings_make() || !gv_table()) {
        port_log("d3d: GPU vertex stage NOT made: CPU path\n");
        return 0;
    }
    if (!gv_cache_start()) {
        port_log("d3d: no vertex compiler worker, using CPU vertices\n");
        return 0;
    }
    port_log("d3d: GPU vertex stage ready in %llu ms, indices in the %s ring\n", GetTickCount64() - t, s_gv_raw_index ? "vertex" : "index");
    return s_gv_state = 1;
}

/* The draw's raw vertices (each stream's span once, or the gathered vertices), its indices less lo, record, constants
 * (xbp_d3d_gv_ring.h) */
static int gv_buffers(const u32 *idx, u32 ni, const XbpTexInfo *ti, u32 slots, int keep_uv, int wide, int pre, u32 *ibase)
{
    const XbpGvDraw *g = g_xbp_gv;
    GvRecord *r = g->record;
    const u8 *gb[16];
    u32 gs[16], ge[16], gp[16], gn[16], ga[16], group[16], ng = 0, total = 0, n = g->gather ? g->gathered : g->span;
    u32 tables = g->fixed ? (u32)(sizeof r->tex + r->flags[3] * sizeof r->light[0]) : 0;
    u32 rest = ((tables + 15u) & ~15u) + (s_gv_raw_index ? (ni * 4u + 15u) & ~15u : 0);
    u8 *p;
    for (u32 k = 0; k < 16u; k++) {
        u32 j = 0, end;
        if (!(r->in[k][3] & 0x10000u)) continue;
        while (j < ng && (gb[j] != g->base[k] || gs[j] != g->stride[k])) j++;
        if (j == ng) gb[j] = g->base[k], gs[j] = g->stride[k], ge[j] = 0, ng++;
        end = r->in[k][2] + xbp_vsh_type_bytes(r->in[k][3] & 255u);
        ge[j] = end > ge[j] ? end : ge[j];
        group[k] = j;
    }
    for (u32 j = 0; j < ng; j++) { /* gn: its bytes; ga: where its copy still is in the ring, or GV_COPY */
        gp[j] = g->gather ? (ge[j] + 3u) & ~3u : gs[j];
        gn[j] = g->gather ? gp[j] * n : (n - 1u) * gs[j] + ge[j];
        ga[j] = g->gather ? GV_COPY : gv_keep_find(gb[j], gn[j]);
        if (ga[j] == GV_COPY) total += (gn[j] + 15u) & ~15u;
    }
    if (!s_gv_raw_pos || s_gv_raw_pos + total + rest > GV_RAW) { /* this draw starts a lap: earlier copies are gone */
        s_gv_raw_pos = 0, s_gv_lap++, total = 0;
        for (u32 j = 0; j < ng; j++) ga[j] = GV_COPY, total += (gn[j] + 15u) & ~15u;
        if (total + rest > GV_RAW) return 0;
    }
    if (total + rest) {
        u32 at = 0;
        if ((p = (u8 *)map(s_gv_raw, &s_gv_raw_pos, total + rest, GV_RAW)) == NULL) return 0;
        p += s_gv_raw_pos;
        for (u32 j = 0; j < ng; j++) {
            if (ga[j] != GV_COPY) continue;
            ga[j] = s_gv_raw_pos + at;
            if (g->gather) gv_gather(p + at, gp[j], gb[j], gs[j], g->gather, n, ge[j]);
            else memcpy(p + at, gb[j], gn[j]), gv_keep_put(gb[j], gn[j], ga[j]);
            at += (gn[j] + 15u) & ~15u;
        }
        if (tables) {
            memcpy(p + at, r->tex, sizeof r->tex), memcpy(p + at + sizeof r->tex, r->light, r->flags[3] * sizeof r->light[0]);
            r->pad_head[0] = s_gv_raw_pos + at;
            at += (tables + 15u) & ~15u;
        }
        if (s_gv_raw_index) gv_indices((u32 *)(p + at), idx, ni, g->lo), *ibase = (s_gv_raw_pos + at) / 4u;
        ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)s_gv_raw, 0);
        s_gv_raw_pos += total + rest;
    }
    for (u32 k = 0; k < 16u; k++)
        if (r->in[k][3] & 0x10000u) r->in[k][0] = ga[group[k]] + r->in[k][2], r->in[k][1] = gp[group[k]];
    r->pad_head[1] = wide != 0;
    if (wide) { /* xbp_d3d_scale.h widen_projection's terms, by its operations */
        float ratio = view_ratio(), sx = ratio > 1 ? 1 / ratio : 1, sy = ratio < 1 ? ratio : 1, cx = 0, cy = 0, kx, ky;
        if (pre && g_xd.vp[2] > 0 && g_xd.vp[3] > 0) {
            cx = (2 * g_xd.vp[0] + g_xd.vp[2]) / (float)s_w - 1;
            cy = 1 - (2 * g_xd.vp[1] + g_xd.vp[3]) / (float)s_h;
        }
        kx = cx * (1 - sx), ky = cy * (1 - sy);
        memcpy(&r->pad_head[2], &sx, 4), memcpy(&r->pad_head[3], &sy, 4), memcpy(&r->pad_head[4], &kx, 4), memcpy(&r->pad_head[5], &ky, 4);
    }
    for (u32 i = 0; i < 4u; i++) {
        int scale = i < slots && !keep_uv && ti[i].w;
        r->uvdiv[i][0] = scale ? (f32x)ti[i].w : 0, r->uvdiv[i][1] = scale ? (f32x)ti[i].h : 0;
    }
    if (!s_gv_raw_index) {
        if ((p = (u8 *)map(s_ib, &s_ipos, ni, RING_I)) == NULL) return 0;
        *ibase = s_ipos;
        gv_indices((u32 *)p + s_ipos, idx, ni, g->lo);
        ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)s_ib, 0);
        s_ipos += ni;
    }
    return gv_constants(r, g->fixed);
}

/* After the pipeline's binds: the draw's vertex shader and index buffer, and for a GPU-vertex draw its ring, record
 * and constants */
static void gv_bind(ID3D11DeviceContext *c)
{
    const XbpGvDraw *g = g_xbp_gv;
    ID3D11VertexShader *vs = !g ? s_vs : (ID3D11VertexShader *)g->vs;
    if (vs != s_vs_bound) ID3D11DeviceContext_VSSetShader(c, vs, NULL, 0), s_vs_bound = vs;
    ID3D11Buffer *ib = g && s_gv_raw_index ? s_gv_raw : s_ib;
    if (ib != s_ib_bound) ID3D11DeviceContext_IASetIndexBuffer(c, ib, DXGI_FORMAT_R32_UINT, 0), s_ib_bound = ib;
    if (!g) return;
    if (!s_gv_bound) ID3D11DeviceContext_VSSetShaderResources(c, 8, 2, s_gv_srv), s_gv_bound = 1, s_gv_vc_bound = 0;
    UINT first = s_gv_rec_at / 16u, count = s_gv_rec_bytes / 16u;
    ID3D11DeviceContext1_VSSetConstantBuffers1(s_ctx1, 2, 1, &s_gv_cb, &first, &count);
    if (!g->fixed && s_gv_vc_bound != s_gv_vc_at + 1u) {
        UINT vfirst = s_gv_vc_at / 16u, vcount = GV_VC_SLOT / 16u;
        ID3D11DeviceContext1_VSSetConstantBuffers1(s_ctx1, 3, 1, &s_gv_cb, &vfirst, &vcount);
        s_gv_vc_bound = s_gv_vc_at + 1u;
    }
}
