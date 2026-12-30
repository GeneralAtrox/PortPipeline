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
    if (g->vc_hi && s_gv_vc_bound != s_gv_vc_at + 1u) {
        UINT vfirst = s_gv_vc_at / 16u, vcount = ((s_gv_vc_bytes + 255u) & ~255u) / 16u;
        ID3D11DeviceContext1_VSSetConstantBuffers1(s_ctx1, 3, 1, &s_gv_cb, &vfirst, &vcount);
        s_gv_vc_bound = s_gv_vc_at + 1u;
    }
}
