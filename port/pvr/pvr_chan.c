/* One list's draws alone on black, one shader value at a time, matching FlycastRedux's QA channel dump: blending off,
 * every channel from the depth and stencil the list starts with (on a private copy: the frame's stay untouched), one
 * target per list and channel kept over the frame's TA passes and renders. The pixel shader is pvr.hlsl compiled with
 * PVR_CHAN by the system's d3dcompiler when the option is given, so the play build's shaders do not change.
 * Nearest existing: pvr_fcap.c - records the frame's resolved target list by list, not one list's shader inputs. */
#include <stdlib.h>
#include <string.h>
#include "pvr_chan.h"
#include "pvr_pipeline.h"
#include "frame_capture.h"
#include "platform.h"
#pragma warning(push)
#pragma warning(disable : 4115 4201)
#include <d3dcompiler.h> /* after gfx.h: the COM macros */
#pragma warning(pop)

#define CHANNELS 6u
#define OUT_W 640u
#define OUT_H 480u
typedef HRESULT(WINAPI *CompileFile)(LPCWSTR, const D3D_SHADER_MACRO *, ID3DInclude *, LPCSTR, LPCSTR, UINT, UINT,
                                     ID3DBlob **, ID3DBlob **);

static u32 g_lists; /* a bit per PVRX_LIST_* asked for */
static int g_forced, g_ready;
static char g_dir[400];
static ID3D11PixelShader *g_ps;
static ID3D11Buffer *g_mode_cb;
static ID3D11DepthStencilState *g_nearest;
static ID3D11Texture2D *g_depth, *g_stage, *g_target[PVRX_LISTS][CHANNELS];
static ID3D11DepthStencilView *g_dsv;
static ID3D11RenderTargetView *g_rtv[PVRX_LISTS][CHANNELS];

static void fail(const char *why)
{
    port_log("qa-channel: %s\n", why);
    port_exit("qa-channel", 2);
}

static u32 parse_lists(const char *names)
{
    static const struct { const char *name; u32 list; } known[] = {
        {"opaque", PVRX_LIST_OPAQUE}, {"punch_through", PVRX_LIST_PUNCH}, {"translucent", PVRX_LIST_TRANSLUCENT}};
    u32 mask = 0;
    if (!strcmp(names, "all")) names = "opaque,punch_through,translucent";
    for (;;) {
        size_t n = strcspn(names, ",");
        u32 i = 0;
        while (i < 3u && (strlen(known[i].name) != n || memcmp(known[i].name, names, n))) i++;
        if (i == 3u) return 0;
        mask |= 1u << known[i].list;
        if (!names[n]) return mask;
        names += n + 1;
    }
}

int pvr_chan_option(const char *arg, const char *value)
{
    int dir = !strcmp(arg, "--qa-channel-dir");
    if (!dir && strcmp(arg, "--qa-channel-dump")) return 0;
    if (!value || !*value) fail("the option needs a value");
    else if (dir) {
        if (strlen(value) >= sizeof g_dir) fail("--qa-channel-dir is too long");
        strcpy_s(g_dir, sizeof g_dir, value);
    } else if (!(g_lists = parse_lists(value))) fail("--qa-channel-dump takes opaque, punch_through, translucent or all");
    return 2;
}

void pvr_chan_force(void) { g_forced = 1; }

static void make_dirs(const char *path)
{
    char part[sizeof g_dir];
    strcpy_s(part, sizeof part, path);
    for (char *p = part + 1; *p; p++) {
        char c = *p;
        if ((c != '\\' && c != '/') || p[-1] == ':') continue;
        *p = 0;
        (void)port_create_directory(part, NULL);
        *p = c;
    }
    (void)port_create_directory(part, NULL);
}

/* pvr.hlsl beside this source file, as the build's fxc read it. */
static int compile_shader(void)
{
    static const D3D_SHADER_MACRO macros[] = {{"PVR_CHAN", "1"}, {NULL, NULL}};
    char path[600], *name;
    WCHAR wide[600];
    ID3DBlob *code = NULL, *err = NULL;
    HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
    CompileFile fn = dll ? (CompileFile)(void *)GetProcAddress(dll, "D3DCompileFromFile") : NULL;
    int ok;
    if (!fn) return 0;
    strcpy_s(path, sizeof path - 16, __FILE__);
    name = strrchr(path, '\\');
    if (strrchr(path, '/') > name) name = strrchr(path, '/');
    strcpy_s(name ? name + 1 : path, 16, "pvr.hlsl");
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, (int)_countof(wide))) return 0;
    ok = SUCCEEDED(fn(wide, macros, NULL, "ps_main", "ps_5_0",
                      D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_WARNINGS_ARE_ERRORS, 0, &code, &err)) &&
         SUCCEEDED(ID3D11Device_CreatePixelShader(g_gfx.dev, ID3D10Blob_GetBufferPointer(code),
                                                  ID3D10Blob_GetBufferSize(code), NULL, &g_ps));
    if (err) port_log("qa-channel: %s\n", (const char *)ID3D10Blob_GetBufferPointer(err));
    if (err) ID3D10Blob_Release(err);
    if (code) ID3D10Blob_Release(code);
    return ok;
}

/* Depth copy, staging copy, mode constants, and the depth test that leaves the nearest fragment: what the autosort
 * resolve's back-to-front order shows with blending off. The sizes are the draw target's, fixed for a QA run. */
static int setup(void)
{
    D3D11_TEXTURE2D_DESC d;
    D3D11_BUFFER_DESC b = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_DEPTH_STENCIL_DESC z;
    ID3D11Resource *depth = NULL;
    if (!compile_shader()) return 0;
    ID3D11DepthStencilView_GetResource(g_pvr_dsv, &depth);
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)depth, &d);
    ID3D11Resource_Release(depth);
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_depth)) ||
        FAILED(ID3D11Device_CreateDepthStencilView(g_gfx.dev, (ID3D11Resource *)g_depth, NULL, &g_dsv))) return 0;
    ID3D11Texture2D_GetDesc(g_gfx.draw, &d);
    d.Usage = D3D11_USAGE_STAGING, d.BindFlags = d.MiscFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (d.SampleDesc.Count != 1 || d.Format != DXGI_FORMAT_R8G8B8A8_UNORM ||
        FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_stage))) return 0;
    memset(&z, 0, sizeof z);
    z.DepthEnable = TRUE, z.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, z.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    return SUCCEEDED(ID3D11Device_CreateDepthStencilState(g_gfx.dev, &z, &g_nearest)) &&
           SUCCEEDED(ID3D11Device_CreateBuffer(g_gfx.dev, &b, NULL, &g_mode_cb));
}

static int target(u32 list, u32 c)
{
    static const f32 black[4] = {0};
    D3D11_TEXTURE2D_DESC d;
    if (g_rtv[list][c]) return 1;
    ID3D11Texture2D_GetDesc(g_gfx.draw, &d);
    d.BindFlags = D3D11_BIND_RENDER_TARGET, d.MiscFlags = 0;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_target[list][c])) ||
        FAILED(ID3D11Device_CreateRenderTargetView(g_gfx.dev, (ID3D11Resource *)g_target[list][c], NULL, &g_rtv[list][c])))
        return 0;
    ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, g_rtv[list][c], black);
    return 1;
}

static void draws(const PvrScene *s, u32 pass, u32 list, int autosort)
{
    for (u32 i = s->range[pass][list][0]; i < s->range[pass][list][1]; i++) {
        const PvrBatch *b = &s->batch[i];
        u32 mode = pvr_depth_mode(list, b->isp, autosort);
        ID3D11SamplerState *smp;
        if (!b->count || !mode) continue; /* mode 0: depth never */
        smp = pvr_sampler_state(b->tsp, b->uv_out, pvr_tex_pack_mode(g_pvr_batch_srvs[i]));
        ID3D11DeviceContext_PSSetShaderResources(g_gfx.ctx, 0, 1, &g_pvr_batch_srvs[i]);
        ID3D11DeviceContext_PSSetSamplers(g_gfx.ctx, 0, 1, &smp);
        if (g_pvr_debug & PVR_DBG_NODEPTH) mode = 7u;
        ID3D11DeviceContext_OMSetDepthStencilState(g_gfx.ctx,
            autosort && list == PVRX_LIST_TRANSLUCENT ? g_nearest : pvr_depth_state(list, b->isp, mode),
            b->flags & PVR_BF_SHADOW ? 0x80u : 0u);
        pvr_scissor(b);
        ID3D11DeviceContext_Draw(g_gfx.ctx, b->count, b->first);
    }
}

/* The draw target's size read back as 640x480 RGB, each pixel the nearest one (no mixing of neighbouring values). */
static int write_png(ID3D11Texture2D *tex, const char *path)
{
    D3D11_TEXTURE2D_DESC d;
    D3D11_MAPPED_SUBRESOURCE m;
    u8 *rgb = malloc(OUT_W * OUT_H * 3u);
    int ok = 0;
    ID3D11Texture2D_GetDesc(tex, &d);
    ID3D11DeviceContext_CopyResource(g_gfx.ctx, (ID3D11Resource *)g_stage, (ID3D11Resource *)tex);
    if (rgb && SUCCEEDED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)g_stage, 0, D3D11_MAP_READ, 0, &m))) {
        for (u32 y = 0; y < OUT_H; y++) {
            const u8 *row = (const u8 *)m.pData + (size_t)((2u * y + 1u) * d.Height / (2u * OUT_H)) * m.RowPitch;
            for (u32 x = 0; x < OUT_W; x++)
                memcpy(rgb + (y * OUT_W + x) * 3u, row + (size_t)((2u * x + 1u) * d.Width / (2u * OUT_W)) * 4u, 3);
        }
        ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)g_stage, 0);
        ok = fcap_write_png_rgb(path, OUT_W, OUT_H, rgb, OUT_W * 3u);
    }
    free(rgb);
    return ok;
}

/* Once, at the first list drawn: every option is read by now. */
static void check_options(void)
{
    int dumping = g_forced;
    for (int i = 1; i < __argc && !dumping; i++) dumping = !strcmp(__argv[i], "--qa-pass-dump-frame");
    if (!*g_dir || !dumping) fail("--qa-channel-dump requires --qa-pass-dump-frame and --qa-channel-dir");
    make_dirs(g_dir);
}

void pvr_chan_list(u32 pass, u32 list, int autosort, const PvrScene *s, int is_target, int gpu_blend)
{
    static const char *const list_name[PVRX_LISTS] = {[PVRX_LIST_OPAQUE] = "opaque", [PVRX_LIST_PUNCH] = "punch_through",
                                                      [PVRX_LIST_TRANSLUCENT] = "translucent"};
    static const char *const channel[CHANNELS] = {"isolated", "tex", "base_col", "offset_col", "fog", "alpha"};
    static int checked;
    ID3D11DeviceContext *cx = g_gfx.ctx;
    ID3D11Resource *depth = NULL;
    ID3D11Buffer *none = NULL;
    if (!g_lists) return;
    if (!checked) check_options(), checked = 1;
    if (!(is_target || g_forced) || !(g_lists & 1u << list)) return;
    if (!g_ready && !(g_ready = setup())) fail("the channel shader or its targets could not be made (pvr.hlsl?)");
    ID3D11DepthStencilView_GetResource(g_pvr_dsv, &depth);
    ID3D11DeviceContext_PSSetShader(cx, g_ps, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(cx, 2, 1, &g_mode_cb);
    ID3D11DeviceContext_OMSetBlendState(cx, NULL, NULL, 0xffffffffu); /* blending off */
    for (u32 c = 0; c < CHANNELS; c++) {
        u32 mode[4] = {c + 1u};
        char path[500];
        if (!target(list, c)) fail("a channel target could not be made");
        ID3D11DeviceContext_CopyResource(cx, (ID3D11Resource *)g_depth, depth);
        ID3D11DeviceContext_OMSetRenderTargets(cx, 1, &g_rtv[list][c], g_dsv);
        ID3D11DeviceContext_UpdateSubresource(cx, (ID3D11Resource *)g_mode_cb, 0, NULL, mode, 0, 0);
        draws(s, pass, list, autosort);
        ID3D11DeviceContext_OMSetRenderTargets(cx, 0, NULL, NULL);
        snprintf(path, sizeof path, "%s\\pass_%s_%s.png", g_dir, list_name[list], channel[c]);
        if (!write_png(g_target[list][c], path)) fail("a channel picture could not be written");
    }
    ID3D11Resource_Release(depth);
    ID3D11DeviceContext_PSSetConstantBuffers(cx, 2, 1, &none);
    pvr_bind_pipeline(gpu_blend);
}
