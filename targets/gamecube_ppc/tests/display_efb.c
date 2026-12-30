/* Run against the GX replay host. Red display pixels must never reach green guest tiles. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gc_gx_display.h"
#include "gc_gx_fcap.h"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); exit(1); } } while (0)

static void check_display(u32 w, u32 h, u32 samples)
{
    ID3D11Resource *res;
    D3D11_TEXTURE2D_DESC desc;
    const float red[4] = {1, 0, 0, 1};
    CHECK(gx_display_rt && gx_display_depth);
    ID3D11RenderTargetView_GetResource(gx_display_rt, &res);
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)res, &desc);
    ID3D11Resource_Release(res);
    CHECK(desc.Width == w && desc.Height == h && desc.SampleDesc.Count == samples);
    ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, gx_display_rt, red);
    ID3D11DeviceContext_ClearDepthStencilView(g_gfx.ctx, gx_display_depth, D3D11_CLEAR_DEPTH, 0, 0);
}

static void check_mirror(u32 w, u32 h)
{
    ID3D11Resource *res;
    D3D11_TEXTURE2D_DESC desc;
    ID3D11ShaderResourceView *view = gx_display_map(0);
    CHECK(view);
    ID3D11ShaderResourceView_GetResource(view, &res);
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)res, &desc);
    CHECK(desc.Width == w && desc.Height == h && desc.SampleDesc.Count == 1);
    u8 *pixel = gx_read_pixels((ID3D11Texture2D *)res, 0, 0, 1, 1);
    CHECK(pixel && !memcmp(pixel, "\xff\x00\x00\xff", 4));
    free(pixel);
    ID3D11Resource_Release(res);
}

static void check_size(u32 k, u32 w, u32 h, u32 samples)
{
    const u32 rgba8 = 12u << 3;
    u8 *mem = gc_ram(0x1000, 128);
    CHECK(mem);
    if (k) gx_display_configure(k, samples);
    else gx_display_size(0, w, h, samples);
    if (!w) w = g_gfx.out_w, h = g_gfx.out_h;
    gx_display_begin();
    if (k != 1 || samples > 1) check_display(w, h, samples);
    else CHECK(!gx_display_pending() && !gx_display_rt && !gx_display_map(0));
    CHECK(gc_gx_efb_peek(0xc8000000) == 0xff00ff00);
    CHECK(gc_gx_efb_peek(0xc8400000) == 0xffffff);

    gx_tex_efb_copy(0x1000, rgba8, g_gxd.efb, 2, 3, 8, 4);
    if (gx_display_rt) {
        /* Round each edge independently. These expectations use integer arithmetic. */
        u32 mw = (10*w + 320)/640 - (2*w + 320)/640;
        u32 mh = (7*h + 264)/528 - (3*h + 264)/528;
        if (mw && mh) check_mirror(mw, mh);
        else CHECK(!gx_display_map(0));
    }
    memset(mem, 0, 128);
    memset(mem + 64, 0x5a, 32);
    gx_tex_efb_dirty(0x1040, 32);
    /* Changing the copy's footprint forces writeback of the first two RGBA8 tiles.
     * Green encodes as FF 00 in both the AR and GB halves of each tile. */
    gx_tex_efb_copy(0x1000, rgba8, g_gxd.efb, 2, 3, 4, 4);
    for (unsigned i = 0; i < 128; i++)
        CHECK(mem[i] == ((i >= 64 && i < 96) ? 0x5a : (i & 1) ? 0 : 255));
    printf("PASS %ux%u EFB, %ux MSAA, native colour, depth and dirty tile\n", w, h, samples);
}

static void check_mode(u32 k, u32 samples)
{
    check_size(k, GX_EFB_W * k, GX_EFB_H * k, samples);
}

static void project(const f32 in[6], u32 ortho, f32 out[6])
{
    (void)ortho;
    memcpy(out, in, 6 * sizeof *in);
}

static void check_fractional_copy(void)
{
    const float red[4] = {1, 0, 0, 1};
    g_gfx.wide_k = 4.0f / 3.0f;
    CHECK(gx_projection_add(1, project, NULL));
    gx_display_begin();
    CHECK(gx_display_rt);
    ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, gx_display_rt, red);
    gx_tex_efb_copy(0x1000, 12u << 3, g_gxd.efb, 0, 3, 8, 4);
    check_mirror(11, 4);
    gx_tex_efb_copy(0x1000, 12u << 3, g_gxd.efb, 2, 3, 8, 4);
    check_mirror(10, 4);
    gx_display_remove(1);
    gx_display_begin();
    CHECK(!gx_display_pending());
    puts("PASS fractional scale mirror resize");
}

static int span(const GxVtx *v, u32 n)
{
    return v && n == 4;
}

/* Skies uses the same overscanned sprite for a solid CMPR backdrop and
 * the narration. Even a single transparent texel makes a mask artwork. */
static void check_backdrop(GxVtx v[4])
{
    ID3D11SamplerState *samp;
    u8 *mem = gc_ram(0x12000, 32);
    CHECK(mem);
    memset(mem, 0, 32);
    for (u32 i = 0; i < 4; ++i) v[i].pos[0] *= 1.1f;
    g_gx.bp[0x88] = (14u << 20) | (7u << 10) | 7u;
    g_gx.bp[0x94] = 0x12000 >> 5;
    for (u32 i = 0; i < 2; ++i) {
        gx_tex_solid = 0;
        CHECK(gx_tex_bind(0, &samp, NULL));
        gx_display_prepare(v, 4, 0);
        CHECK(gx_display_span); /* decode, then cache hit */
    }
    g_gx.bp[0] = 1u << 10;
    g_gx.bp[0x28] |= 0x41u << 12;
    gx_display_prepare(v, 4, 0);
    CHECK(!gx_display_span); /* stage 1 samples a different map */
    g_gx.bp[0] = 0;
    g_gx.bp[0x28] = 0x40;
    v[0].pos[1] = 0.5f;
    gx_display_prepare(v, 4, 0);
    CHECK(!gx_display_span); /* partial reveal band */
    v[0].pos[1] = -1;
    mem[31] = 3; /* final CMPR texel is transparent black */
    gx_tex_invalidate();
    gx_tex_solid = 0;
    CHECK(gx_tex_bind(0, &samp, NULL));
    gx_display_prepare(v, 4, 0);
    CHECK(!gx_display_span);
    puts("PASS solid sprite backdrop, second TEV map, reveal band and alpha-only texture change");
}

static void check_wide(void)
{
    GxVtx in[4] = {0}, out;
    const f32 k[6] = {2, 0.25f};
    D3D11_VIEWPORT vp = {0, 0, 640, 528, 0, 1};
    D3D11_RECT sc = {32, 0, 608, 528};
    CHECK(gx_span_add(1, span) && gx_projection_add(2, gx_hor_plus, NULL));
    g_gfx.wide_k = 2;
    gx_display_size(0, 1920, 1080, 4);
    gx_display_begin();
    check_display(1920, 1080, 4);
    gx_display_rect(&vp, &sc);
    CHECK(vp.Width == 1920 && vp.Height == 1080 && sc.left == 96 && sc.right == 1824);
    memcpy(g_gx.xf + 0x1020, k, sizeof k);
    g_gx.xf[0x1026] = 0;
    in[0].pos[0] = 1.5f, in[0].pos[1] = 1, in[0].pos[3] = 2;
    gx_display_prepare(in, 4, 0);
    gx_xf_display(&out, in, 1);
    CHECK(!gx_display_span && out.pos[0] == 0.5f && out.pos[1] == 1 && in[0].pos[0] == 1.5f);
    g_gx.xf[0x1026] = 1;
    gx_display_prepare(in, 4, 0);
    CHECK(gx_display_span);
    gx_display_remove(1);
    gx_display_prepare(in, 4, 0);
    gx_xf_display(&out, in, 1);
    CHECK(gx_proj_hook && !gx_display_span && out.pos[0] == 1.5f);
    for (u32 i = 0; i < 4; ++i) {
        in[i].pos[0] = (i & 1) ? 1.0f : -1.0f;
        in[i].pos[1] = (i & 2) ? 1.0f : -1.0f;
        in[i].pos[3] = 1;
    }
    g_gx.bp[0x28] = 0;
    gx_display_prepare(in, 4, 0);
    CHECK(gx_display_span); /* a uniform screen tint */
    g_gx.xf[0x1026] = 0;
    g_gx.bp[0x40] = 7;
    gx_display_prepare(in, 4, 0);
    CHECK(gx_display_span); /* perspective near-plane tint */
    g_gx.bp[0x40] |= 16u;
    gx_display_prepare(in, 4, 0);
    CHECK(!gx_display_span); /* ordinary depth-writing geometry */
    g_gx.xf[0x1026] = 1;
    g_gx.bp[0x28] = 0x40;
    gx_display_prepare(in, 4, 0);
    CHECK(!gx_display_span); /* full-size textured menu */
    check_backdrop(in);
    g_gx.bp[0x28] = 0;
    in[0].pos[0] = 0;
    gx_display_prepare(in, 4, 0);
    CHECK(!gx_display_span); /* partial panel */
    gx_display_size(0, 640, 528, 1);
    gx_display_begin();
    check_display(640, 528, 1);
    gx_tex_efb_copy(0x1000, 12u << 3, g_gxd.efb, 0, 3, 8, 4);
    check_mirror(8, 4);
    gx_display_remove(2);
    gx_display_configure(1, 1);
    gx_display_begin();
    CHECK(!gx_display_pending());
    puts("PASS off-axis Hor+, separate span ownership, custom viewport and native-sized mirror");
}

static unsigned order;

static void overlay(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11RenderTargetView *rt, const u32 r[4], void *user)
{
    CHECK(dev == g_gfx.dev && ctx == g_gfx.ctx && rt == g_gfx.frame_rtv);
    CHECK(r[0] == 80 && !r[1] && r[2] == 480 && r[3] == 480);
    CHECK(*(unsigned *)user == ++order);
}

static int skip(u64 key, const GxVtx *v, u32 count, void *user)
{
    CHECK(*(unsigned *)user == 1 && count == 4 && v);
    return key == 42;
}

static void insert_red(void)
{
    const float red[4] = {1, 0, 0, 1};
    CHECK(gx_display_rt && gx_display_depth);
    ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, gx_display_rt, red);
}
static void edit_vertex(GxVtx *v, u32 n) { CHECK(n == 4); v[0].pos[0] = 7; }
static GxScenePass scene(u64 key, const GxVtx *v, u32 n)
{
    CHECK(v && n == 4);
    GxScenePass p = {0};
    if (key == 43) p.insert = insert_red, p.edit = edit_vertex;
    return p;
}

static void check_overlay(void)
{
    unsigned first = 1, second = 2;
    GxVtx v[4] = {0};
    CHECK(gx_overlay_register(1, overlay, skip, &first));
    CHECK(!gx_overlay_register(1, overlay, NULL, &first));
    CHECK(!gx_overlay_register(2, overlay, skip, &second));
    CHECK(gx_overlay_register(2, overlay, NULL, &second));
    gx_display_begin();
    gx_display_prepare(v, 4, 41);
    CHECK(!gx_display_rt);
    gx_display_prepare(v, 4, 42);
    CHECK(gx_display_rt);
    ID3D11Resource *res;
    ID3D11RenderTargetView_GetResource(gx_display_rt, &res);
    u8 *pixel = gx_read_pixels((ID3D11Texture2D *)res, 0, 0, 1, 1);
    CHECK(pixel && !memcmp(pixel, "\x00\xff\x00\xff", 4));
    free(pixel);
    ID3D11Resource_Release(res);
    check_display(GX_EFB_W, GX_EFB_H, 1);
    CHECK(gc_gx_efb_peek(0xc8000000) == 0xff00ff00 && gc_gx_efb_peek(0xc8400000) == 0xffffff);
    gx_overlay_draw();
    CHECK(order == 2);
    gx_display_begin();
    CHECK(!gx_display_rt);
    gx_display_remove(1);
    CHECK(!gx_draw_skip_hook && gx_overlay_count == 1);
    gx_display_remove(2);
    gx_display_begin();
    CHECK(!gx_overlay_count && !gx_display_pending());
    GxVtx out[4];
    D3D11_BOX box = {0, 0, 0, 8, 4, 1};
    CHECK(gx_scene_add(3, scene) && !gx_scene_add(4, scene));
    gx_display_begin();
    gx_display_prepare(v, 4, 42);
    CHECK(!gx_display_rt);
    gx_display_prepare(v, 4, 43);
    gx_xf_display(out, v, 4);
    CHECK(out[0].pos[0] == 7 && !v[0].pos[0] && !gx_display_map(63));
    gx_display_copy(63, &box);
    CHECK(gx_display_map(63) && gc_gx_efb_peek(0xc8000000) == 0xff00ff00);
    gx_display_remove(3);
    gx_display_begin();
    CHECK(!gx_scene_edit && !gx_scene_hook && !gx_display_pending());
    puts("PASS overlay order, scene insertion, copied vertices, native snapshot and removal");
}

/* A red/blue pair between black scanlines. The 1:2:1 vertical filter
 * leaves 127 in each bright channel. Shared U,V are -1,39 with luma 33,12.
 * The green surrounding EFB must not bleed into the two-pixel rectangle. */
static void check_xfb(void)
{
    static const u8 pixels[24] = {0,0,0,255, 0,0,0,255, 255,0,0,255, 0,0,255,255, 0,0,0,255, 0,0,0,255};
    static const u8 middle[8] = {100,7,36,255, 76,0,11,255};
    const u32 rect[4] = {0,0,2,3};
    D3D11_BOX box = {4,4,0,6,7,1};
    CHECK(SetEnvironmentVariableA("GC_XFB_COPY", "1"));
    ID3D11DeviceContext_UpdateSubresource(g_gfx.ctx, (ID3D11Resource *)g_gxd.efb, 0, &box, pixels, 8, 0);
    g_gx.bp[0x52] = 0x4003;
    g_gx.bp[0x53] = 0x30a208;
    g_gx.bp[0x54] = 0x00820a;
    gx_efb_blit_target(4, 4, 2, 3, g_gfx.draw_rtv, rect);
    u8 *out = gx_read_pixels(g_gfx.frame, 0, 0, 2, 3);
    CHECK(out && !memcmp(out + 8, middle, sizeof middle));
    CHECK(!memcmp(out, out + 16, 8) && out[0] == 50);
    free(out);
    puts("PASS XFB vertical filter, shared chroma and rectangle borders");
}

/* A 4x2 I8 texture has three independently padded 32-byte levels. */
static void check_mips(void)
{
    D3D11_TEXTURE2D_DESC tex;
    D3D11_SAMPLER_DESC desc;
    ID3D11Resource *res;
    ID3D11SamplerState *samp;
    ID3D11ShaderResourceView *srv;
    u64 key, changed, base;
    u8 *mem = gc_ram(0x10000, 96);
    CHECK(mem);
    for (u32 i = 0; i < 3; ++i) memset(mem + 32u * i, 0x11 + 0x33 * (int)i, 32);
    g_gx.bp[0x80] = 0xd0 | (0xf0u << 9);
    g_gx.bp[0x84] = 0x2008;
    g_gx.bp[0x88] = 0x100403;
    g_gx.bp[0x94] = 0x10000 >> 5;
    srv = gx_tex_bind(0, &samp, &key);
    CHECK(srv && samp);
    ID3D11SamplerState_GetDesc(samp, &desc);
    CHECK(desc.MinLOD == 0.5f && desc.MaxLOD == 2 && desc.MipLODBias == -0.5f);
    CHECK(desc.Filter == D3D11_FILTER_MIN_MAG_MIP_LINEAR);
    ID3D11ShaderResourceView_GetResource(srv, &res);
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)res, &tex);
    CHECK(tex.Width == 4 && tex.Height == 2 && tex.MipLevels == 3);
    ID3D11DeviceContext_CopySubresourceRegion(g_gfx.ctx, (ID3D11Resource *)g_gxd.efb, 0, 0, 0, 0, res, 2, NULL);
    ID3D11Resource_Release(res);
    u8 *out = gx_read_pixels(g_gxd.efb, 0, 0, 1, 1);
    CHECK(out && out[0] == 0x77);
    free(out);
    g_gx.bp[0x84] = 0;
    CHECK(gx_tex_bind(0, &samp, &base) && base != key);
    g_gx.bp[0x84] = 0x2008;
    CHECK(gx_tex_bind(0, &samp, &changed) && changed == key);
    mem[64] = 0xee;
    gx_tex_invalidate();
    CHECK(gx_tex_bind(0, &samp, &changed) && changed != key);
    puts("PASS tiled mip levels, sampler LOD and last-level invalidation");
}

/* Skies' mirrored cloud strips share an edge through the eye plane.
 * Both ends should land on the same subpixel after perspective divide. */
static void check_clip(void)
{
    D3D11_VIEWPORT vp = {0, 0, 640, 480, 0, 1};
    D3D11_RECT sc = {0, 0, 640, 480};
    GxVtx v[3] = {0};
    v[0].pos[3] = 303.045f;
    v[1].pos[3] = -237.901f;
    for (int i = 0; i < 2; i++) {
        float w = v[i].pos[3];
        v[i].pos[0] = (i ? 0.499f : 0.501f) * w / 320;
        gx_xf_snap(&v[i], 0, 0, 640, 480);
        float x = v[i].pos[0] * 320 / w;
        CHECK(x > 0.4999f && x < 0.5001f);
    }
    v[2].pos[3] = 1;
    CHECK(!gx_outside(v, 3, &vp, &sc));
    for (int i = 0; i < 3; i++) v[i].pos[0] = 401;
    CHECK(gx_outside(v, 3, &vp, &sc));
    sc.right++;
    CHECK(!gx_outside(v, 3, &vp, &sc));
    sc.right--;
    v[2].pos[0] = -401;
    CHECK(!gx_outside(v, 3, &vp, &sc));
    puts("PASS snapped cloud edge and conservative clip planes");
}

int gc_gpu_replay(int argc, char **argv)
{
    const float green[4] = {0, 1, 0, 1};
    (void)argc;
    (void)argv;
    CHECK(gx_replay_device(1) && gx_dev_ready());
    ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, g_gxd.efb_rtv, green);
    ID3D11DeviceContext_ClearDepthStencilView(g_gfx.ctx, g_gxd.dsv, D3D11_CLEAR_DEPTH, 1, 0);
    check_mode(1, 1);
    check_mode(2, 1);
    check_mode(2, 4);
    check_mode(2, 1);
    check_mode(4, 1);
    check_mode(4, 4);
    check_mode(3, 2);
    check_size(0, 1920, 1080, 4);
    check_size(0, 1379, 811, 2);
    check_size(0, 1379, 811, 1);
    check_size(0, 320, 240, 1);
    check_size(0, 1, 1, 1);
    check_size(0, 0, 0, 2);
    check_mode(1, 4);
    check_mode(1, 1);
    check_wide();
    check_fractional_copy();
    check_overlay();
    check_mips(); /* Exercise live RGB sampling before the XFB diagnostic is enabled. */
    check_xfb();
    check_clip();
    return 0;
}
