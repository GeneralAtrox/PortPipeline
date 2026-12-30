/* Windowless differential through the real GX decoder, XF, submission and TEV shaders. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gc_gx_display.h"
#include "gc_gx_fcap.h"
#include "gc_gx_texstore.h"
#include "gc_gx_xf_gpu.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static void setup(void)
{
    const float matrix[12] = {1,0,0,0, 0,1,0,0, 0,0,1,0};
    const float view[6] = {320,-264,16777215,662,606,16777215};
    const float proj[6] = {1.125f,0.125f,1,0,0,-0.25f};
    memcpy(g_gx.xf, matrix, sizeof matrix);
    memcpy(g_gx.xf + 0x101a, view, sizeof view);
    memcpy(g_gx.xf + 0x1020, proj, sizeof proj);
    g_gx.cp[0x50] = 0x2200;
    g_gx.cp[0x70] = 9 | (5 << 14);
    g_gx.xf[0x1009] = g_gx.xf[0x100e] = g_gx.xf[0x1010] = 1;
    g_gx.bp[0x20] = (355 << 12) | 350;
    g_gx.bp[0x21] = (961 << 12) | 850;
    g_gx.bp[0x40] = 0x17;
    g_gx.bp[0x41] = 24;
    g_gx.bp[0xc0] = 0xfffa;
    g_gx.bp[0xc1] = 0xffd0;
    g_gx.bp[0xf3] = 63 << 16;
    g_gx.bp[0xf6] = 4;
    g_gx.bp[0xf7] = 14;
    ++gx_tev_gen;
}

static void vertices(u8 data[5][16])
{
    static const float pos[][3] = {{-.88f,.84f,-1}, {-.73f,-.63f,-1.25f}, {.45f,.77f,-1},
                                   {.84f,-.86f,-1}, {1.35f,.24f,-1}};
    for (u32 i = 0; i < 5; i++) {
        for (u32 j = 0; j < 3; j++) {
            u32 bits;
            memcpy(&bits, &pos[i][j], 4);
            for (u32 k = 0; k < 4; k++) data[i][4*j+k] = (u8)(bits >> (24 - 8*k));
        }
        data[i][12] = (u8)(i*50), data[i][13] = 164, data[i][14] = (u8)(255-i*40), data[i][15] = 255;
    }
}

static void draw(int gpu, int ortho)
{
    u8 data[5][16];
    vertices(data);
    g_gx.xf[0x1026] = (u32)ortho;
    gx_xf_gpu = gpu;
    u64 before, after, uploads;
    /* Queue an unsupported draw first. Its display packet must precede
     * both immediate passes, even when the GPU draw reuses all TEV state. */
    u32 gens = g_gx.xf[0x103f];
    g_gx.xf[0x103f] = 2;
    g_gx.xf[0x1041] = 1u << 4; /* emboss */
    data[0][13] = 11;
    gx_draw(GX_DRAW_TRIANGLES, 0, 3, data[0], 48);
    data[0][13] = 164;
    g_gx.xf[0x103f] = gens;
    gx_submit_stats(&before, &uploads);
    gx_draw(GX_DRAW_TRISTRIP, 0, 5, data[0], sizeof data);
    g_gx.xf[0x101a] ^= 0x80000000;
    gx_draw(GX_DRAW_TRIANGLES, 0, 3, data[0], 48);
    g_gx.xf[0x101a] ^= 0x80000000;
    gx_submit_stats(&after, &uploads);
    /* A CPU fallback cannot pass by comparing the oracle with itself. */
    /* Batched: the queued CPU draw, then both GPU draws in one, whose flip is
     * per draw. The display's draws wait in its pass and are not counted here. */
    if (gpu) CHECK(gx_xf_gpu && after - before == 2);
    gx_submit_sync();
}

static u8 *read_target(int display, u32 w, u32 h)
{
    if (!display) return gx_read_pixels(g_gxd.efb, 0, 0, w, h);
    ID3D11Resource *texture;
    ID3D11ShaderResourceView_GetResource(gx_display_resolve(), &texture);
    u8 *pixels = gx_read_pixels((ID3D11Texture2D *)texture, 0, 0, w, h);
    ID3D11Resource_Release(texture);
    return pixels;
}

static ULONG device_refs(void)
{
    gx_submit_invalidate();
    ID3D11DeviceContext_ClearState(g_gfx.ctx);
    ID3D11DeviceContext_Flush(g_gfx.ctx);
    ID3D11Device_AddRef(g_gfx.dev);
    return ID3D11Device_Release(g_gfx.dev);
}

static void compare(u32 w, u32 h, int ortho, u32 samples)
{
    const float black[4] = {0};
    ULONG baseline = 0;
    u8 *cpu[2] = {NULL, NULL};
    gx_submit_invalidate();
    gx_display_size(w ? 0 : 1, w, h, samples);
    gx_display_begin();
    CHECK(!!gx_display_rt == !!w);
    if (g_gx.bp[0x28]) {
        /* The primary copy is yellow, the display copy cyan. */
        const float yellow[4] = {1,1,0,1}, cyan[4] = {0,1,1,1};
        ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, g_gxd.efb_rtv, yellow);
        ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, gx_display_rt, cyan);
        gx_tex_efb_copy(0x1000, 12u << 3, g_gxd.efb, 0, 0, 8, 8);
        CHECK(gx_display_map(0));
    }
    for (int gpu = 0; gpu < 2; gpu++) {
        ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, g_gxd.efb_rtv, black);
        ID3D11DeviceContext_ClearDepthStencilView(g_gfx.ctx, g_gxd.dsv, D3D11_CLEAR_DEPTH, 1, 0);
        if (w) {
            ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, gx_display_rt, black);
            ID3D11DeviceContext_ClearDepthStencilView(g_gfx.ctx, gx_display_depth, D3D11_CLEAR_DEPTH, 1, 0);
        }
        draw(gpu, ortho);
        for (int d = 0; d <= !!w; d++) {
            u32 width = d ? w : GX_EFB_W, height = d ? h : GX_EFB_H;
            u8 *pixels = read_target(d, width, height);
            CHECK(pixels);
            if (g_gx.bp[0x28]) {
                u8 *center = pixels + 4 * ((height / 2) * width + width / 2);
                CHECK(center[1] == 255 && center[d ? 2 : 0] == 255 && !center[d ? 0 : 2]);
            }
            if (!gpu) { cpu[d] = pixels; continue; }
            u32 changed = 0, lit = 0;
            for (u32 i = 0; i < width * height; ++i) {
                changed += memcmp(cpu[d] + 4*i, pixels + 4*i, 4) != 0;
                lit += pixels[4*i+1] != 0;
            }
            printf("%ux%u ortho=%d samples=%u lit=%u differing pixels=%u\n", width, height, ortho, samples, lit, changed);
            free(pixels);
            free(cpu[d]);
            CHECK(lit > 1000 && !changed);
        }
        if (!gpu) baseline = device_refs();
        else {
            gx_xf_drop();
            CHECK(device_refs() == baseline);
        }
    }
}

/* Count only successful GPU XF draws, independently of CPU batching and mirror submissions. */
extern u64 gx_xf_test_draws;
static u64 scene_key, current_key;
static int calls, overlay_ctx, first_ctx;

static void overlay(ID3D11Device *dev, ID3D11DeviceContext *c, ID3D11RenderTargetView *rt, const u32 rect[4], void *ctx)
{
    (void)dev; (void)c; (void)rt; (void)rect; (void)ctx;
}

static int need_cpu(u32 prim, u32 count, u64 key, void *ctx)
{
    CHECK(prim == GX_DRAW_TRIANGLES && count == 3 && key == current_key);
    if (ctx == &overlay_ctx) return g_gx.xf[0x1026] != 0;
    if (ctx == &first_ctx) return 0;
    CHECK(ctx == &scene_key);
    return key == scene_key;
}

static int skip(u64 key, const GxVtx *v, u32 n, void *ctx)
{
    CHECK(ctx == &overlay_ctx && key == current_key && v && n == 3 && ++calls == 1);
    return g_gx.xf[0x1026] != 0;
}

static GxScenePass first(u64 key, const GxVtx *v, u32 n)
{
    GxScenePass pass = {0};
    CHECK(v && n == 3 && key == current_key && ++calls == 2);
    return pass;
}

static void insert(void)
{
    const float red[4] = {1,0,0,1};
    CHECK(++calls == 4);
    ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, gx_display_rt, red);
}

static void edit(GxVtx *v, u32 n)
{
    CHECK(++calls == 5 && n == 3);
    for (u32 i = 0; i < n; ++i) v[i].pos[0] += 0.5f * v[i].pos[3];
}

static GxScenePass select_scene(u64 key, const GxVtx *v, u32 n)
{
    GxScenePass pass = {0};
    CHECK(v && n == 3 && key == current_key && ++calls == 3);
    if (key == scene_key) pass.insert = insert, pass.edit = edit;
    return pass;
}

static void filter_case(const char *name, int ortho, u32 address, int expect_gpu)
{
    const float black[4] = {0};
    u8 *cpu[2] = {NULL, NULL}, data[5][16];
    vertices(data);
    g_gx.xf[0x1026] = (u32)ortho;
    g_gx.bp[0x94] = address >> 5;
    current_key = gx_tex_hash(gc_ram(address, 32), 32);
    int expected = ortho ? 1 : current_key == scene_key ? 5 : 3;
    for (int gpu = 0; gpu < 2; ++gpu) {
        gx_submit_invalidate();
        ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, g_gxd.efb_rtv, black);
        ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, gx_display_rt, black);
        ID3D11DeviceContext_ClearDepthStencilView(g_gfx.ctx, g_gxd.dsv, D3D11_CLEAR_DEPTH, 1, 0);
        ID3D11DeviceContext_ClearDepthStencilView(g_gfx.ctx, gx_display_depth, D3D11_CLEAR_DEPTH, 1, 0);
        calls = 0;
        gx_xf_gpu = gpu;
        u64 before = gx_xf_test_draws;
        gx_draw(GX_DRAW_TRIANGLES, 0, 3, data[0], 48);
        gx_submit_sync();
        CHECK(gx_xf_test_draws - before == (u64)(gpu && expect_gpu));
        CHECK(calls == (gpu && expect_gpu ? 0 : expected));
        CHECK(!!gx_scene_edit == (expected == 5));
        for (int d = 0; d < 2; ++d) {
            u32 w = d ? 1379 : GX_EFB_W, h = d ? 811 : GX_EFB_H;
            u8 *pixels = read_target(d, w, h);
            CHECK(pixels);
            if (!gpu) { cpu[d] = pixels; continue; }
            u32 changed = 0, lit = 0;
            for (u32 i = 0; i < w*h; ++i) {
                changed += memcmp(cpu[d] + 4*i, pixels + 4*i, 4) != 0;
                lit += pixels[4*i+1] != 0;
            }
            CHECK((d && ortho) ? !lit : lit > 1000);
            CHECK(pixels[0] == (d && expected == 5 ? 255 : 0));
            printf("%s display=%d GPU XF=%llu callbacks=%d differing pixels=%u\n", name, d,
                   (unsigned long long)(gx_xf_test_draws - before), calls, changed);
            free(cpu[d]);
            free(pixels);
            CHECK(!changed);
        }
    }
}

static void filters(void)
{
    /* Same state and geometry, different contents on the first enabled map. */
    memset(gc_ram(0x2000, 32), 0x55, 32);
    memset(gc_ram(0x2020, 32), 0xaa, 32);
    scene_key = gx_tex_hash(gc_ram(0x2020, 32), 32);
    g_gx.bp[0x28] = 0x40;
    g_gx.bp[0x88] = (7u << 10) | 7u;
    ++gx_tev_gen;
    CHECK(gx_overlay_register_ex(2, overlay, skip, &overlay_ctx, need_cpu));
    CHECK(gx_scene_add_ex(3, first, need_cpu, &first_ctx));
    CHECK(gx_scene_add_ex(4, select_scene, need_cpu, &scene_key));
    filter_case("scene insert/edit", 0, 0x2020, 0);
    filter_case("all miss after edit", 0, 0x2000, 1);
    filter_case("overlay skip", 1, 0x2000, 0);
    filter_case("all miss after skip", 0, 0x2000, 1);
    g_gx.xf[0x103f] = 1;
    g_gx.xf[0x1040] = 3u << 7; /* binormal */
    filter_case("unsupported XF", 0, 0x2000, 0);
    g_gx.xf[0x103f] = g_gx.xf[0x1040] = 0;
    gx_display_remove(2);
    CHECK(gx_overlay_register(2, overlay, skip, &overlay_ctx));
    filter_case("legacy overlay", 0, 0x2000, 0);
    gx_display_remove(2);
    gx_display_remove(4);
    CHECK(gx_overlay_register_ex(2, overlay, skip, &overlay_ctx, need_cpu));
    CHECK(gx_scene_add(4, select_scene));
    filter_case("legacy second scene", 0, 0x2000, 0);
    gx_display_remove(4);
    gx_display_remove(3);
    gx_display_remove(2);
    gx_xf_drop();
    g_gx.xf[0x103f] = 1;
    g_gx.bp[0x41] = 25;
    g_gx.bp[0x40] = 3; /* LESS cannot be a perspective sprite. */
    CHECK(!gx_display_needs_vertices(6, 6));
    g_gx.bp[0x40] = 7;
    CHECK(gx_display_needs_vertices(6, 6));
    g_gx.xf[0x103f] = 0;
    g_gx.bp[0x40] = 0x17;
    g_gx.bp[0x41] = 24;
    g_gx.bp[0x28] = g_gx.bp[0x88] = g_gx.bp[0x94] = 0;
    ++gx_tev_gen;
}

/* Exercise real normal decoding, independent RGB/alpha and both mask halves.
 * A fallback would compare the CPU oracle with itself, so count GPU draws. */
static void lighting(void)
{
    const float normal[9] = {1,0,0, 0,1,0, 0,0,1};
    const float light[12] = {.25f,.5f,.25f, 1,.2f,.1f, 0,0,1, 0,0,2};
    const float black[4] = {0};
    u8 src[5][16], data[5][28];
    vertices(src);
    for (u32 i = 0; i < 5; ++i) {
        memcpy(data[i], src[i], 12);
        memcpy(data[i] + 12, src[(i+1)%5], 12);
        data[i][20] ^= 128; /* normal faces the light */
        memcpy(data[i] + 24, src[i] + 12, 4);
    }
    g_gx.cp[0x50] |= 1u << 11;
    g_gx.cp[0x70] |= 4u << 10;
    g_gx.xf[0x100a] = 0x10101010;
    g_gx.xf[0x100c] = 0xffffffff;
    for (u32 j = 0; j < 8; ++j) {
        g_gx.xf[0x603 + 16*j] = j ? 0x170c0911 : 0xaf8ba763;
        memcpy(g_gx.xf + 0x604 + 16*j, light, sizeof light);
    }
    for (u32 mode = 0; mode < 4; ++mode) {
        /* At +Z, float-only normalisation gives 76.5 red (rounds to
         * 76) instead of 76.50001 (77). Keep the light far from the mesh. */
        const float far_pos[3] = {2969376256.f,934375360.f,1513010432.f};
        memcpy(g_gx.xf + 0x400, normal, sizeof normal);
        if (!mode) memset(g_gx.xf + 0x400, 0, 8 * sizeof(float));
        memcpy(g_gx.xf + 0x60a, mode ? light + 6 : far_pos, sizeof far_pos);
        g_gx.xf[0x100e] = 0x106 | (mode << 9) | (mode ? 0x7838 : 0);
        g_gx.xf[0x1010] = 0x87 | ((mode ^ 2) << 9);
        u8 *image[2];
        for (int gpu = 0; gpu < 2; ++gpu) {
            gx_xf_gpu = gpu;
            u64 before = gx_xf_test_draws;
            ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, g_gxd.efb_rtv, black);
            ID3D11DeviceContext_ClearDepthStencilView(g_gfx.ctx, g_gxd.dsv, D3D11_CLEAR_DEPTH, 1, 0);
            gx_draw(GX_DRAW_TRISTRIP, 0, 5, data[0], sizeof data);
            gx_submit_sync();
            CHECK(gx_xf_test_draws - before == (u64)gpu);
            image[gpu] = read_target(0, GX_EFB_W, GX_EFB_H);
            CHECK(image[gpu] && image[gpu][4 * (264 * GX_EFB_W + 320)]);
        }
        CHECK(!memcmp(image[0], image[1], 4 * GX_EFB_W * GX_EFB_H));
        free(image[0]);
        free(image[1]);
    }
    gx_xf_drop();
    setup();
}

/* Isolate XF and mirror lifetimes from the host's process-lifetime TEV cache. */
static void lifetime(void)
{
    GxIn in[3] = {0};
    const u32 indices[3] = {0,1,2};
    D3D11_VIEWPORT vp = {0,0,640,528,0,1};
    CHECK(gx_replay_device(1));
    gx_display_configure(2, 1);
    gx_display_begin();
    CHECK(gx_display_rt && gx_xf_upload(in, 3, indices, 3, &vp, 0, 0));
    gx_xf_drop();
    gx_display_configure(1, 1);
    gx_display_begin();
    ID3D11RenderTargetView_Release(g_gfx.frame_rtv);
    ID3D11Texture2D_Release(g_gfx.frame);
    ID3D11DeviceContext_ClearState(g_gfx.ctx);
    ID3D11DeviceContext_Flush(g_gfx.ctx);
    ID3D11DeviceContext_Release(g_gfx.ctx);
    ULONG refs = ID3D11Device_Release(g_gfx.dev);
    printf("XF and display device refs=%lu\n", refs);
    CHECK(!refs);
    memset(&g_gfx, 0, sizeof g_gfx);
}

int gc_gpu_replay(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    CHECK(gx_xf_gpu);
    setup();
    lifetime();
    CHECK(gx_replay_device(1) && gx_dev_ready());
    lighting();
    compare(0, 0, 0, 1);
    compare(1280, 1056, 0, 1);
    CHECK(gx_projection_add(1, gx_hor_plus, NULL));
    g_gfx.wide_k = 4.f / 3.f;
    compare(1379, 811, 0, 1);
    compare(1379, 811, 1, 1);
    filters();
    g_gx.bp[0x28] = 0x40;
    g_gx.bp[0x88] = (6u << 20) | (7u << 10) | 7u;
    g_gx.bp[0x94] = 0x1000 >> 5;
    g_gx.bp[0xc0] = 0xfff8;
    g_gx.xf[0x103f] = 1;
    ++gx_tev_gen;
    compare(1379, 811, 0, 1);
    setup();
    g_gx.xf[0x103f] = g_gx.bp[0x28] = 0;
    gx_submit_batch_enabled = 0;
    compare(1280, 720, 0, 4);
    g_gfx.wide_k = 1;
    g_gfx.tall_k = 1.25f;
    compare(810, 1080, 1, 1);
    gx_xf_drop();
    return 0;
}
