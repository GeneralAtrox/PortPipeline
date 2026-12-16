/* --qa-channel-dump P[,P2...] (--qa-channel-dir DIR, default channels): each listed pass of the --dump-passes frame
 * (its zero-based pass_index in passes.json) is drawn again, draw by draw, onto seven clean black (0,0,0,0) targets,
 * one per shader tap, written at the frame's end as 640x480 RGB8 PNGs DIR\pass_PPP_<tap>.png for a 1:1 comparison
 * with XemuHelpers' channels (u_chan_mode 1..7):
 *   isolated     the final combiner's RGB with blending off, so the pass's own contribution shows alone
 *   t0, t1       stage 0 and stage 1 texture samples
 *   t3_refl      stage 3's texture sample (the 0x0C DOT_RFLCT_SPEC cube reflection, a stage-3 glow)
 *   refl_vec     the vector of the stage-3 0x0C cube lookup (else the last cube lookup's, else the dot-product normal
 *                N), as saturate(normalize(R) * 0.5 + 0.5); black where there is none
 *   v0_diffuse, v1_specular   the interpolated vertex colours
 * Each tap draw runs just before the real draw, against a copy of the real depth-stencil buffer as it stands then and
 * under the draw's own depth, stencil, cull, viewport and scissors: occluded pixels stay black and the pass's own depth
 * writes order its draws as on screen. The real target and depth are untouched.
 * The taps are channel builds of the draw shaders (XBP_DRAW_CHANNEL in xbp_d3d_shader.h), compiled on first use. Off,
 * the cost is the test of g_xbp_chan_on in xbp_gpu_draw and the shaders in use are unchanged.
 *
 * Nearest existing: xbp_d3d_passes.c (--dump-passes) - reads each pass's target afterwards, over everything drawn before
 * it and through the final shader only; this redraws one pass alone through each tap, using that unit's numbering. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xbp_d3d.h"
#include "present.h"

#define MAX_LIST 16u
#define TAPS 7u
#define OUT_W 640u
#define OUT_H 480u

static const char *const k_tap[TAPS] = {"isolated", "t0", "t1", "t3_refl", "refl_vec", "v0_diffuse", "v1_specular"};
static u32 s_list[MAX_LIST], s_nlist, s_pass = ~0u, s_draws, s_warned;
static char s_dir[MAX_PATH] = "channels";
static ID3D11PixelShader *s_ps[2];
static int s_tried[2];
static ID3D11Buffer *s_cb[TAPS];
static ID3D11BlendState *s_blend;
static ID3D11Texture2D *s_tex[TAPS], *s_ztex;
static ID3D11RenderTargetView *s_rtv[TAPS];
static ID3D11DepthStencilView *s_zdsv;
static D3D11_TEXTURE2D_DESC s_zdesc;
static D3D11_DEPTH_STENCIL_VIEW_DESC s_zview;

int xbp_chan_option(const char *arg, const char *value)
{
    if (!strcmp(arg, "--qa-channel-dump")) {
        for (const char *p = value; *p && s_nlist < MAX_LIST; p = strchr(p, ',') ? strchr(p, ',') + 1 : "")
            if (*p >= '0' && *p <= '9') s_list[s_nlist++] = (u32)atoi(p);
        g_xbp_chan_on = s_nlist != 0;
    } else if (!strcmp(arg, "--qa-channel-dir")) snprintf(s_dir, sizeof s_dir, "%s", value);
    else return 0;
    return 2;
}

static int wanted(u32 pass)
{
    for (u32 i = 0; i < s_nlist; i++)
        if (s_list[i] == pass) return 1;
    return 0;
}

/* The channel shader, its seven mode buffers and an opaque blend: made once, on the first listed pass */
static int ready(int program)
{
    if (!s_tried[program]) {
        ID3D11VertexShader *vs = NULL;
        s_tried[program] = 1;
        (void)gfx_shaders(xbp_chan_source(program), program ? "xbp_chan_program" : "xbp_chan_main", &vs, &s_ps[program]);
        if (vs) ID3D11VertexShader_Release(vs);
        port_log("qa-channel: %s channel shader %s\n", program ? "programmable" : "fixed-function",
                 s_ps[program] ? "compiled" : "NOT compiled");
    }
    for (u32 m = 0; m < TAPS; m++) {
        u32 mode[4] = {0, 0, 0, 0};
        D3D11_BUFFER_DESC b = {sizeof mode, D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        D3D11_SUBRESOURCE_DATA d;
        if (s_cb[m]) continue;
        mode[0] = m + 1u;
        d.pSysMem = mode, d.SysMemPitch = 0, d.SysMemSlicePitch = 0;
        if (FAILED(ID3D11Device_CreateBuffer(g_gfx.dev, &b, &d, &s_cb[m]))) return 0;
    }
    if (!s_blend) {
        D3D11_BLEND_DESC d;
        memset(&d, 0, sizeof d);
        d.RenderTarget[0].SrcBlend = d.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        d.RenderTarget[0].DestBlend = d.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
        d.RenderTarget[0].BlendOp = d.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        d.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(ID3D11Device_CreateBlendState(g_gfx.dev, &d, &s_blend))) return 0;
    }
    return s_ps[program] != NULL;
}

static void release_targets(void)
{
    for (u32 m = 0; m < TAPS; m++) {
        if (s_rtv[m]) ID3D11RenderTargetView_Release(s_rtv[m]), s_rtv[m] = NULL;
        if (s_tex[m]) ID3D11Texture2D_Release(s_tex[m]), s_tex[m] = NULL;
    }
    if (s_zdsv) ID3D11DepthStencilView_Release(s_zdsv), s_zdsv = NULL;
    if (s_ztex) ID3D11Texture2D_Release(s_ztex), s_ztex = NULL;
}

/* Seven black targets the size and sample count of the pass's own */
static int begin(ID3D11RenderTargetView *rtv)
{
    static const float black[4] = {0, 0, 0, 0};
    ID3D11Resource *res = NULL;
    D3D11_TEXTURE2D_DESC d;
    ID3D11RenderTargetView_GetResource(rtv, &res);
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)res, &d);
    ID3D11Resource_Release(res);
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM, d.MipLevels = 1, d.ArraySize = 1, d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_RENDER_TARGET, d.CPUAccessFlags = 0, d.MiscFlags = 0;
    for (u32 m = 0; m < TAPS; m++) {
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &s_tex[m])) ||
            FAILED(ID3D11Device_CreateRenderTargetView(g_gfx.dev, (ID3D11Resource *)s_tex[m], NULL, &s_rtv[m])))
            return release_targets(), 0;
        ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, s_rtv[m], black);
    }
    return 1;
}

/* A depth-stencil buffer like the real one, to copy it into before each tap draw; *src: the real buffer (a reference) */
static ID3D11DepthStencilView *depth_copy(ID3D11DepthStencilView *dsv, ID3D11Resource **src)
{
    D3D11_TEXTURE2D_DESC d;
    D3D11_DEPTH_STENCIL_VIEW_DESC v;
    memset(&d, 0, sizeof d), memset(&v, 0, sizeof v);
    ID3D11DepthStencilView_GetResource(dsv, src);
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)*src, &d);
    ID3D11DepthStencilView_GetDesc(dsv, &v);
    if (s_zdsv && !memcmp(&d, &s_zdesc, sizeof d) && !memcmp(&v, &s_zview, sizeof v)) return s_zdsv;
    if (s_zdsv) ID3D11DepthStencilView_Release(s_zdsv), s_zdsv = NULL;
    if (s_ztex) ID3D11Texture2D_Release(s_ztex), s_ztex = NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &s_ztex)) ||
        FAILED(ID3D11Device_CreateDepthStencilView(g_gfx.dev, (ID3D11Resource *)s_ztex, &v, &s_zdsv)))
        return NULL;
    s_zdesc = d, s_zview = v;
    return s_zdsv;
}

/* In xbp_gpu_draw with the draw's whole state bound, just before the real draw (under gfx_lock) */
void xbp_chan_draw(int program, u32 indices, u32 first, float sx, float sy)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    ID3D11RenderTargetView *rtv = NULL;
    ID3D11DepthStencilView *dsv = NULL, *zcopy = NULL;
    ID3D11BlendState *bs = NULL;
    ID3D11PixelShader *ps = NULL;
    ID3D11Resource *zsrc = NULL;
    ID3D11Buffer *none = NULL;
    float factor[4] = {0, 0, 0, 0};
    UINT mask = 0xFFFFFFFFu;
    u32 pass = xbp_passes_index();
    if (s_pass != ~0u && pass != s_pass) xbp_chan_flush();
    if (!wanted(pass)) return;
    if (xbp_query_counting()) { /* the tap draws would join a visibility count the game reads */
        if (!s_warned++) port_log("qa-channel: pass %u: a visibility test is counting; no taps drawn\n", pass);
        return;
    }
    program = program != 0;
    if (!ready(program)) return;
    ID3D11DeviceContext_OMGetRenderTargets(c, 1, &rtv, &dsv);
    if (rtv && s_pass == ~0u && begin(rtv)) s_pass = pass;
    if (!rtv || s_pass != pass || (dsv && !(zcopy = depth_copy(dsv, &zsrc)))) goto done;
    ID3D11DeviceContext_OMGetBlendState(c, &bs, factor, &mask);
    ID3D11DeviceContext_PSGetShader(c, &ps, NULL, NULL);
    ID3D11DeviceContext_OMSetBlendState(c, s_blend, NULL, 0xFFFFFFFFu);
    ID3D11DeviceContext_PSSetShader(c, s_ps[program], NULL, 0);
    for (u32 m = 0; m < TAPS; m++) {
        if (zcopy) {
            ID3D11DeviceContext_OMSetRenderTargets(c, 0, NULL, NULL);
            ID3D11DeviceContext_CopyResource(c, (ID3D11Resource *)s_ztex, zsrc);
        }
        ID3D11DeviceContext_OMSetRenderTargets(c, 1, &s_rtv[m], zcopy);
        ID3D11DeviceContext_PSSetConstantBuffers(c, 1, 1, &s_cb[m]);
        xbp_scissor_draw(c, indices, first, sx, sy);
    }
    ID3D11DeviceContext_PSSetConstantBuffers(c, 1, 1, &none);
    ID3D11DeviceContext_PSSetShader(c, ps, NULL, 0);
    ID3D11DeviceContext_OMSetBlendState(c, bs, factor, mask);
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &rtv, dsv);
    s_draws++;
done:
    if (ps) ID3D11PixelShader_Release(ps);
    if (bs) ID3D11BlendState_Release(bs);
    if (zsrc) ID3D11Resource_Release(zsrc);
    if (dsv) ID3D11DepthStencilView_Release(dsv);
    if (rtv) ID3D11RenderTargetView_Release(rtv);
}

static void be32(u8 *p, u32 v) { p[0] = (u8)(v >> 24), p[1] = (u8)(v >> 16), p[2] = (u8)(v >> 8), p[3] = (u8)v; }

static u32 crc(u32 c, const u8 *p, size_t n)
{
    c = ~c;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static void chunk(FILE *f, const char *type, const u8 *data, u32 n)
{
    u8 h[8];
    be32(h, n), memcpy(h + 4, type, 4);
    fwrite(h, 1, 8, f);
    if (n) fwrite(data, 1, n, f);
    be32(h, crc(crc(0, h + 4, 4), data, n));
    fwrite(h, 1, 4, f);
}

/* The w x h RGBA picture, area-averaged to 640x480, as an RGB8 PNG (zlib stored blocks) */
static int write_rgb(const char *path, const u8 *rgba, u32 w, u32 h)
{
    const size_t row = 1u + OUT_W * 3u, raw = row * OUT_H, blocks = (raw + 65534u) / 65535u;
    u8 *img = (u8 *)malloc(raw), *z = (u8 *)malloc(raw + blocks * 5u + 6u), ihdr[13];
    size_t at = 2, done = 0;
    u32 a = 1, b = 0;
    FILE *f = NULL;
    int ok = 0;
    if (!img || !z) goto out;
    for (u32 oy = 0; oy < OUT_H; oy++) {
        u32 y0 = oy * h / OUT_H, y1 = (oy + 1u) * h / OUT_H;
        if (y1 <= y0) y1 = y0 + 1u;
        img[oy * row] = 0;
        for (u32 ox = 0; ox < OUT_W; ox++) {
            u32 x0 = ox * w / OUT_W, x1 = (ox + 1u) * w / OUT_W, sum[3] = {0, 0, 0}, n;
            if (x1 <= x0) x1 = x0 + 1u;
            n = (x1 - x0) * (y1 - y0);
            for (u32 y = y0; y < y1; y++)
                for (u32 x = x0; x < x1; x++)
                    for (u32 ch = 0; ch < 3u; ch++) sum[ch] += rgba[((size_t)y * w + x) * 4u + ch];
            for (u32 ch = 0; ch < 3u; ch++) img[oy * row + 1u + ox * 3u + ch] = (u8)((sum[ch] + n / 2u) / n);
        }
    }
    z[0] = 0x78, z[1] = 0x01;
    while (done < raw) {
        size_t len = raw - done < 65535u ? raw - done : 65535u;
        z[at++] = (u8)(done + len == raw), z[at++] = (u8)len, z[at++] = (u8)(len >> 8);
        z[at++] = (u8)~len, z[at++] = (u8)(~len >> 8);
        for (size_t i = 0; i < len; i++) a = (a + img[done + i]) % 65521u, b = (b + a) % 65521u;
        memcpy(z + at, img + done, len), at += len, done += len;
    }
    be32(z + at, b << 16 | a), at += 4;
    be32(ihdr, OUT_W), be32(ihdr + 4, OUT_H);
    ihdr[8] = 8, ihdr[9] = 2, ihdr[10] = ihdr[11] = ihdr[12] = 0;
    if (fopen_s(&f, path, "wb") || !f) goto out;
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    chunk(f, "IHDR", ihdr, 13), chunk(f, "IDAT", z, (u32)at), chunk(f, "IEND", NULL, 0);
    ok = !ferror(f);
    ok = fclose(f) == 0 && ok;
out:
    free(img), free(z);
    return ok;
}

/* When the listed pass ends (the next pass's first draw, or the frame's end): its seven pictures are written */
void xbp_chan_flush(void)
{
    char path[MAX_PATH + 64];
    u32 written = 0;
    if (s_pass == ~0u) return;
    for (char *p = s_dir; *p; p++) /* the directory and its parents */
        if ((*p == '\\' || *p == '/') && p > s_dir && p[-1] != ':') {
            char keep = *p;
            *p = 0, CreateDirectoryA(s_dir, NULL), *p = keep;
        }
    CreateDirectoryA(s_dir, NULL);
    for (u32 m = 0; m < TAPS; m++) {
        u32 w = 0, h = 0;
        u8 *px = s_rtv[m] ? xbp_passes_read(s_rtv[m], &w, &h) : NULL;
        snprintf(path, sizeof path, "%s\\pass_%03u_%s.png", s_dir, s_pass, k_tap[m]);
        written += px && w && h && write_rgb(path, px, w, h);
        free(px);
    }
    port_log("qa-channel: pass %u: %u draws, %u of %u channel pictures in %s\n", s_pass, s_draws, written, TAPS, s_dir);
    release_targets();
    s_pass = ~0u, s_draws = 0;
}
