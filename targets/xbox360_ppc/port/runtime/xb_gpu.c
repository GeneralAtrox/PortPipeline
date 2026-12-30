/* The host side of the picture: what the game's Direct3D 9 calls become on the port base's Direct3D 11 device. There is no
 * command stream and no hardware model: xb_d3d.c turns each entry the game calls into a call here with the values already read
 * from guest memory.
 *
 * The base owns the window, the device, the swap chain and the frame target (base/present.h). The game's targets and full-screen
 * textures use the startup render scale. Window resizes change presentation and the optional scene projection. */
#define COBJMACROS
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "xb.h"
#include "xb_game.h"
#include "console.h"
#include "xb_xenos_colour.h"
#include "present.h"
#include "host.h"
#include "xb_display.h"
#include "session.h"   /* session_replaying: visibility answers wait in a replay */
#include "play_hitch.h"

#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxguid.lib")   /* IID_ID3D11DeviceContext1, for ClearView */

struct XbHostTex {
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
    ID3D11RenderTargetView *rtv;
    ID3D11DepthStencilView *dsv;
    unsigned w, h;
    int format, depth;
    int alpha2;        /* 7e3 colour surface drawn with blending. Pack its stored alpha on the way out of EDRAM. */
    unsigned remade;
    int cube;
    ID3D11Texture3D *vol;   /* a 3D texture (xb_gpu_vol.h), tex 0 */
    unsigned vd;            /* its depth */
    unsigned zstamp;   /* a depth texture: when a depth-writing draw last used it (s_zstamp; XB_DEPTH_RESOLVE takes the surface's latest) */
    int zconv;         /* a depth texture: 1 when it holds 1 - the console's depth (an upside-down range drawn without XB_ZFLIP_VS), 0 the console's own */
    struct XbHostTex *stack;   /* resolved 2D array as a volume for stacked fetches */
    struct XbHostTex *alt;   /* the header's host texture at another shape it has described (xb_gpu_tex) */
};

typedef struct {
    u32 addr;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11GeometryShader *gs;
    ID3D11DomainShader *patch_ds;
    ID3DBlob *vs_code;              /* the vertex shader compiled here, when the build gave no bytecode */
    const void *vs_bytes;           /* the vertex shader's bytecode, for its input layouts: the build's or vs_code's */
    SIZE_T vs_len;
    ID3D11InputLayout *layout;
    unsigned layout_n;
    unsigned vertex_texture, volume_slots, screen_bias, registers;
} HostShader;
extern const unsigned char xb_shader_dxbc[];   /* gen_xbox.py's shader_dxbc.obj: every converted shader compiled at build time */
static void shaders_precreate_start(void);

static ID3D11Device *s_dev;
static XbHostTex *depth_tex(void);
static void depth_srv(XbHostTex *t);
static ID3D11DeviceContext *s_ctx;
static DWORD s_gfx_thread;   /* the thread the window belongs to: the one that draws */
static unsigned s_game_w, s_game_h, s_tgt_w, s_tgt_h;
static float s_scale, s_scale_y;
static int s_ready;
enum { XB_KIT_CB_WORDS = 28 };
static ID3D11Buffer *s_kit_cb;                      /* b2 in every converted shader: viewport off, alpha test */
static ID3D11Buffer *s_cb[2];                      /* vertex and pixel float constants, 256 float4 each */
static float s_const[2][256 * 4];
static u32 s_bool_const[8];
void xb_gpu_bool_constants(const u32 words[8]) { memcpy(s_bool_const, words, sizeof s_bool_const); }
static ID3D11SamplerState *s_sampler;
static ID3D11RasterizerState *s_raster;
static ID3D11BlendState *s_blend;
static ID3D11DepthStencilState *s_depth_off;
static ID3D11VertexShader *s_zq_vs;              /* XB_DEPTH=1: the depth-only quad of a partial depth/stencil clear */
static ID3D11RasterizerState *s_raster_scissor;
static ID3D11DepthStencilState *s_zclear[4];      /* by clear flags >> 8: depth, stencil, both */
static HostShader *s_shader;             /* one for each row of xb_shader_table, made before play (shaders_precreate_start) or at its first draw */
static volatile LONG *s_shader_state;    /* each row's: 0 not made, 1 being made, 2 ready */
static unsigned s_shader_n;
static u32 s_vs_addr, s_ps_addr;
static int s_target_bias[4];   /* each slot's RB_COLOR_INFO exponent bias (xb_gpu_target_bias) */
static int s_target_fmt[4] = {-1, -1, -1, -1};   /* each slot's guest colour format (xb_gpu_target_format), -1 unknown */
static XbHostTex *s_target[4], *s_depth, *s_tex[XB_TEX_SLOTS];
static unsigned s_zstamp;   /* depth-writing draws so far (XbHostTex zstamp) */
static u32 s_tex_guest[XB_TEX_SLOTS];
static struct { float x, y, w, h, zmin, zmax; } s_vp;
static ID3D11VertexShader *s_blit_vs;
static ID3D11PixelShader *s_blit_ps;
/* The display's gamma ramp (xb_gpu_gamma_ramp, xb_xenos_gamma.h): present goes through s_ramp_ps with the ramp in b4 while one is set */
static ID3D11PixelShader *s_ramp_ps;
static ID3D11Buffer *s_ramp_cb;
static float s_ramp[256][4];
static int s_ramp_on, s_ramp_dirty;
static u32 s_ramp_sum;
static unsigned s_frames, s_draws, s_draws0, s_draws_last, s_draws_nothing, s_up_verts;   /* s_up_verts: vertices sent to the host GPU in new buffers */   /* s_draws0: s_draws when the last frame was shown; s_draws_last: the draws of that frame */

#ifndef XB_GPU_REPLAY
#include "scrub_pick.h"
#endif
#include "xb_gpu_window.h"   /* the window kept answering while its thread waits */
static void fcap_clear(const char *kind, u32 flags, const float *rgba, float z, u32 stencil, unsigned rects);   /* xb_gpu_fcap.h */
static void fcap_resolve(XbHostTex *src, XbHostTex *dst, int exp_bias, u32 dst_guest, XbResolveMode mode, const D3D11_BOX *box, UINT x, UINT y);
static void fcap_present(XbHostTex *src);
static void fcap_draw_data(unsigned nverts, unsigned nattr, const float *vdata);   /* XB_FCAP_DRAWS */
static void fcap_draw_after(void);

static void gpu_fail(const char *what, HRESULT hr)
{
    char d[96];
    snprintf(d, sizeof d, "%s failed, HRESULT %08lx", what, (unsigned long)hr);
    xb_stop("d3d_host", d, (u32)hr);
}

static ID3DBlob *compile(const char *src, const char *profile, const char *what)
{
    ID3DBlob *code = 0, *err = 0;
    HRESULT hr = D3DCompile(src, strlen(src), what, 0, 0, "main", profile, 0, 0, &code, &err);
    if (FAILED(hr)) {
        port_log("d3d host: %s did not compile: %s\n", what, err ? (const char *)ID3D10Blob_GetBufferPointer(err) : "(no message)");
        gpu_fail(what, hr);
    }
    if (err) ID3D10Blob_Release(err);
    return code;
}

static const char *const blit_src =
    "Texture2D t : register(t0); SamplerState s : register(s0);\n"
    "struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };\n"
    "O vs(uint i : SV_VertexID) { O o; float2 uv = float2((i << 1) & 2, i & 2); o.uv = uv; o.p = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); return o; }\n"
    "float4 ps(O i) : SV_Target { return float4(t.Sample(s, i.uv).rgb, 1); }\n"
    "float4 flat(float4 p : SV_Position) : SV_Target { return float4(1, 0, 1, 1); }\n"
    "cbuffer Scale : register(b3) { float4 k; float4 region; };\n"
    "float4 scale(float4 p : SV_Position) : SV_Target { float4 c = t.Load(int3(p.xy + region.xy, 0));"
    " if (k.z > 0) c.a = round(saturate(c.a) * 3) / 3;"
    " if (k.y > 0) c = float4(clamp(c.rgb, 0, k.y), saturate(c.a)); c *= k.x; return k.w != 0 ? round(saturate(c) * 255.0) / 255.0 : c; }\n"
    "float4 zcopy(float4 p : SV_Position) : SV_Target { int2 xy = int2(p.xy);"
    " if (region.z > 0) { uint half_index = (uint)floor(p.x / region.z);"
    " xy.x += (int)round((half_index ^ 1u) * region.z) - (int)round(half_index * region.z);"
    " xy.x = min(xy.x, (int)region.w - 1); }"
    " float z = t.Load(int3(xy, 0)).r; z = k.z > 0 ? 1 - z : z; return float4(z, z, z, z); }\n"
    "cbuffer Ramp : register(b4) { float4 rr[256]; };\n"
    "float ramp1(float c, uint ch) { uint x = (uint)(saturate(c) * 1023.0 + 0.5); float4 a = rr[(x >> 3) * 2 + (ch == 2 ? 1 : 0)]; float2 e = ch == 1 ? a.zw : a.xy;"
    " return (e.x + floor(e.y * (float)(x & 7u) / 8.0)) / 1023.0; }\n"
    "float4 ramp(O i) : SV_Target { float3 c = t.Sample(s, i.uv).rgb; return float4(ramp1(c.r, 0), ramp1(c.g, 1), ramp1(c.b, 2), 1); }\n"
    "float4 zq(uint i : SV_VertexID) : SV_Position { float2 uv = float2((i << 1) & 2, i & 2); return float4(uv * float2(2, -2) + float2(-1, 1), k.x, 1); }\n";
/* XB_FLAT_PS=1, a diagnostic: every game draw writes magenta with no blend, to tell geometry that lands nowhere from pixel shaders that write black */
static ID3D11PixelShader *s_flat_ps;
/* a resolve with an exponent bias: the copy, each texel times k.x; with k.y set (XB_COGBOX_7E3=1, xb_xenos_colour.h) the source is first clamped to
 * what a 7e3 target holds, RGB 0..k.y and alpha 0..1 (xb_gpu_draw.h xb_gpu_resolve) */
static ID3D11PixelShader *s_scale_ps;
static ID3D11PixelShader *s_zcopy_ps;   /* XB_DEPTH_RESOLVE: a resolve of the depth surface, the depth in every channel (xb_gpu_resolve) */
static ID3D11Buffer *s_scale_cb;

/* The base's window and device, and the kit's own state on them, made when the game first needs a picture. */
static void gpu_init(void)
{
    D3D11_BUFFER_DESC bd;
    D3D11_SAMPLER_DESC smp;
    D3D11_RASTERIZER_DESC rs;
    D3D11_BLEND_DESC bl;
    D3D11_DEPTH_STENCIL_DESC ds;
    HRESULT hr;
    unsigned k;

    if (s_ready) return;
    /* the device now, the window on the thread that shows the first frame (base/present_window_later.c): Full Auto makes the device on its
     * main thread and shows every frame from its render thread, and a window left on the main thread never had its messages taken */
    if (!gfx_init_window_later()) xb_stop("d3d_host", "the base's device did not open", 0);
    s_gfx_thread = GetCurrentThreadId();
    s_dev = g_gfx.dev;
    s_ctx = g_gfx.ctx;
#ifdef XB_GPU_REPLAY
    s_game_w = g_gfx.out_w;
    s_game_h = g_gfx.out_h;
#else
    s_game_w = port_console.native_w;
    s_game_h = port_console.native_h;
#endif
    s_scale = (float)g_gfx.out_w / s_game_w;
    if ((float)g_gfx.out_h / s_game_h < s_scale) s_scale = (float)g_gfx.out_h / s_game_h;
    s_scale_y = s_scale;
    if (xb_display.multiple) s_scale = s_scale_y = (float)xb_display.multiple;
    else if (xb_display.width) {
        s_scale = (float)xb_display.width / s_game_w;
        s_scale_y = (float)xb_display.height / s_game_h;
    } else if (xb_display.aspect && g_gfx.frame_w && g_gfx.frame_h) {
        s_scale = (float)g_gfx.frame_w / s_game_w;
        s_scale_y = (float)g_gfx.frame_h / s_game_h;
    }
    s_tgt_w = (unsigned)(s_game_w * s_scale + 0.5f);
    s_tgt_h = (unsigned)(s_game_h * s_scale_y + 0.5f);
    port_log("d3d host: output %ux%u, game targets scaled %.3f to %ux%u\n", g_gfx.out_w, g_gfx.out_h, s_scale, s_tgt_w, s_tgt_h);

    for (k = 0; k < 2; k++) {
        memset(&bd, 0, sizeof bd);
        bd.ByteWidth = 256 * 16;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        ID3D11Device_CreateBuffer(s_dev, &bd, 0, &s_cb[k]);
    }
    bd.ByteWidth = XB_KIT_CB_WORDS * sizeof(u32);   /* xb_vte, xb_at, xb_gam, xb_b, xb_sampler16, xb_bias */
    ID3D11Device_CreateBuffer(s_dev, &bd, 0, &s_kit_cb);
    bd.ByteWidth = sizeof s_ramp;
    ID3D11Device_CreateBuffer(s_dev, &bd, 0, &s_ramp_cb);
    bd.ByteWidth = 32;
    ID3D11Device_CreateBuffer(s_dev, &bd, 0, &s_scale_cb);
    memset(&smp, 0, sizeof smp);
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11Device_CreateSamplerState(s_dev, &smp, &s_sampler);
    memset(&rs, 0, sizeof rs);
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_NONE;
    rs.DepthClipEnable = TRUE;
    rs.ScissorEnable = FALSE;
    ID3D11Device_CreateRasterizerState(s_dev, &rs, &s_raster);
    memset(&bl, 0, sizeof bl);
    bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11Device_CreateBlendState(s_dev, &bl, &s_blend);
    memset(&ds, 0, sizeof ds);
    ID3D11Device_CreateDepthStencilState(s_dev, &ds, &s_depth_off);

    {
        /* both entry points live in one source: compile each by name */
        ID3DBlob *code = 0, *err = 0;
        hr = D3DCompile(blit_src, strlen(blit_src), "blit", 0, 0, "vs", "vs_5_0", 0, 0, &code, &err);
        if (FAILED(hr)) gpu_fail("blit vs", hr);
        ID3D11Device_CreateVertexShader(s_dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), 0, &s_blit_vs);
        ID3D10Blob_Release(code);
        hr = D3DCompile(blit_src, strlen(blit_src), "blit", 0, 0, "ps", "ps_5_0", 0, 0, &code, &err);
        if (FAILED(hr)) gpu_fail("blit ps", hr);
        ID3D11Device_CreatePixelShader(s_dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), 0, &s_blit_ps);
        ID3D10Blob_Release(code);
        hr = D3DCompile(blit_src, strlen(blit_src), "blit", 0, 0, "ramp", "ps_5_0", 0, 0, &code, &err);
        if (FAILED(hr)) gpu_fail("gamma ramp ps", hr);
        ID3D11Device_CreatePixelShader(s_dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), 0, &s_ramp_ps);
        ID3D10Blob_Release(code);
        hr = D3DCompile(blit_src, strlen(blit_src), "blit", 0, 0, "scale", "ps_5_0", 0, 0, &code, &err);
        if (FAILED(hr)) gpu_fail("scaled resolve ps", hr);
        ID3D11Device_CreatePixelShader(s_dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), 0, &s_scale_ps);
        ID3D10Blob_Release(code);
        hr = D3DCompile(blit_src, strlen(blit_src), "blit", 0, 0, "zcopy", "ps_5_0", 0, 0, &code, &err);
        if (FAILED(hr)) gpu_fail("depth resolve ps", hr);
        ID3D11Device_CreatePixelShader(s_dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), 0, &s_zcopy_ps);
        ID3D10Blob_Release(code);
        if (xb_depth_on()) {   /* XB_DEPTH=1: the partial depth/stencil clear's quad (depth_rects), drawn under a scissor rectangle */
            hr = D3DCompile(blit_src, strlen(blit_src), "blit", 0, 0, "zq", "vs_5_0", 0, 0, &code, &err);
            if (FAILED(hr)) gpu_fail("depth clear vs", hr);
            ID3D11Device_CreateVertexShader(s_dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), 0, &s_zq_vs);
            ID3D10Blob_Release(code);
            rs.ScissorEnable = TRUE;
            ID3D11Device_CreateRasterizerState(s_dev, &rs, &s_raster_scissor);
            port_log("d3d depth on (XB_DEPTH=0 turns it off): the game's render states 40, 44 and 48 (z enable, compare, z write) drive the host's depth test\n");
        }
        if (getenv("XB_FLAT_PS") && SUCCEEDED(D3DCompile(blit_src, strlen(blit_src), "blit", 0, 0, "flat", "ps_5_0", 0, 0, &code, &err))) {
            ID3D11Device_CreatePixelShader(s_dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), 0, &s_flat_ps);
            ID3D10Blob_Release(code);
        }
    }
    s_ready = 1;
    shaders_precreate_start();
}

#include "xb_gpu_textures.h"
#include "xb_gpu_state.h"
#include "xb_gpu_filter.h"   /* XB_SET_FILTER: s_sf, set_filter_on, xb_gpu_filter_reset, bind_targets */

/* XB_EDRAM: a host texture cleared whole to rgba, the value its tiles' newest writer left (xb_d3d_edram.h) */
void xb_gpu_clear_tex(XbHostTex *t, const float *rgba)
{
    gpu_init();
    if (t && t->rtv) ID3D11DeviceContext_ClearRenderTargetView(s_ctx, t->rtv, rgba);
}

/* clear flags of the platform: colour 0x10 << i for render target i (0xF0 all four), depth 0x100, stencil 0x200. Before 2026-12-09 any colour flag
 * cleared target 0 alone, so targets 1..3 of a multiple-target pass kept the last frame's values */
void xb_gpu_clear(u32 flags, const float *rgba, float z, u32 stencil)
{
    unsigned i;
    gpu_init();
    fcap_clear("whole", flags, rgba, z, stencil, 0);
    for (i = 0; i < 4; i++)
        if ((flags & (0x10u << i)) && s_target[i] && s_target[i]->rtv) ID3D11DeviceContext_ClearRenderTargetView(s_ctx, s_target[i]->rtv, rgba), xb_edram_cleared(s_target[i], rgba);
    if (zlog_frame())
        port_log("zclear %u: flags %x z %g stencil %x, target %ux%u, depth %ux%u%s\n", xb_frame_number(), flags, (double)z, stencil, s_target[0] ? s_target[0]->w : 0,
                 s_target[0] ? s_target[0]->h : 0, s_depth ? s_depth->w : 0, s_depth ? s_depth->h : 0, xb_depth_on() ? ", depth on" : "");
    if ((flags & 0x300) && s_depth && s_depth->dsv) {
        XbHostTex *dt = xb_depth_on() ? depth_tex() : s_depth;   /* XB_DEPTH=1: the depth texture the draws use, at the target's size */
        ID3D11DeviceContext_ClearDepthStencilView(s_ctx, dt->dsv,
                                                   ((flags & 0x100) ? D3D11_CLEAR_DEPTH : 0) | ((flags & 0x200) ? D3D11_CLEAR_STENCIL : 0), z, (UINT8)stencil);
    }
}

#include "xb_gpu_clear.h"

/* A clear of n rectangles {x1, y1, x2, y2} in the game's pixels. Colour through ClearView, which takes rectangles. Depth and stencil
 * views have no rectangle clear: rectangles that cover the whole surface clear it, and part of one stops until a game needs it */
void xb_gpu_clear_rects(u32 flags, const float *rgba, float z, u32 stencil, u32 rects, unsigned n)
{
    static ID3D11DeviceContext1 *c1;
    static int said;
    D3D11_RECT hr[8];
    s32 r[32];
    unsigned i, t;
    fcap_clear("rects", flags, rgba, z, stencil, n);
    gpu_init();
    if (n > 8) xb_stop("d3d_clear", "a clear of more than 8 rectangles", n);
    for (i = 0; i < n * 4; i++) r[i] = (s32)rd32(rects + 4 * i);
    if (said++ < 8) port_log("d3d Clear of %u rectangles, the first %d,%d..%d,%d, flags %x\n", n, r[0], r[1], r[2], r[3], flags);
    for (i = 0; i < n && i < 8; i++) {
        hr[i].left = (LONG)(r[4 * i] * s_scale + 0.5f);
        hr[i].top = (LONG)(r[4 * i + 1] * s_scale_y + 0.5f);
        hr[i].right = (LONG)(r[4 * i + 2] * s_scale + 0.5f);
        hr[i].bottom = (LONG)(r[4 * i + 3] * s_scale_y + 0.5f);
    }
    for (t = 0; t < 4; t++)   /* render target t: colour flag 0x10 << t */
        if ((flags & (0x10u << t)) && s_target[t] && s_target[t]->rtv) {
            HRESULT h;
            if (!c1 && FAILED(h = ID3D11DeviceContext_QueryInterface(s_ctx, &IID_ID3D11DeviceContext1, (void **)&c1))) gpu_fail("ID3D11DeviceContext1", h);
            ID3D11DeviceContext1_ClearView(c1, (ID3D11View *)s_target[t]->rtv, rgba, hr, i);
            xb_edram_written(s_target[t]);
        }
    if ((flags & 0x300) && s_depth && s_depth->dsv) {
        unsigned k, whole = 0;
        for (k = 0; k < i; k++)
            if (hr[k].left <= 0 && hr[k].top <= 0 && hr[k].right >= (LONG)s_depth->w && hr[k].bottom >= (LONG)s_depth->h) whole = 1;
        if (!whole && xb_depth_on()) {   /* XB_DEPTH=1: a depth-only quad per rectangle */
            static int said_quad;
            if (!said_quad++) port_log("d3d depth/stencil clear of part of the surface (%ld,%ld..%ld,%ld, flags %x): a depth-only quad per rectangle\n",
                                       hr[0].left, hr[0].top, hr[0].right, hr[0].bottom, flags);
            depth_rects(flags, z, stencil, hr, i);
            return;
        }
        if (!whole) {   /* first stop: Too Human at about frame 700. Every draw runs with depth off (s_depth_off) so nothing reads it yet;
                         * XB_DEPTH=1 draws a depth-only quad per rectangle (depth_rects) */
            static int said_part;
            if (!said_part++) port_log("d3d depth/stencil clear of part of the surface (%ld,%ld..%ld,%ld, flags %x) skipped: the host keeps depth off\n",
                                       hr[0].left, hr[0].top, hr[0].right, hr[0].bottom, flags);
            return;
        }
        xb_gpu_clear(flags & 0x300, rgba, z, stencil);
    }
}

#include "xb_gpu_query.h"
#include "xb_gpu_draw.h"
#include "xb_gpu_pal.h"   /* XB_GPU_PAL: palette inputs filled by a compute shader */
#include "xb_gpu_fcap.h"   /* the frame capture's records */

#ifdef XB_GPU_REPLAY
u8 *xb_replay_pixels(const XbHostTex *target, unsigned *w, unsigned *h)
{
    return tex_read_rgba8(target ? target->tex : g_gfx.frame, w, h);
}
#endif
