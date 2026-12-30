/* Exercise real D3D11 WARP counters and scanout with the GPU oracle host. */
#include <assert.h>
#include <stdlib.h>
#include <windows.h>
#include "xbp_d3d.h"
#include "xbp_display.h"
#include "present.h"
#include "xbp_d3dx_upload.h"

#ifdef XBP_GPU_REPLAY
/* Drive the production checkpoint implementation on the windowless replay device. */
#include "xbp_d3d_gpu.c"
#include "xbp_rewind_gpu.h"
int xbp_state_loading, g_scrub_replaying;
void rw_bytes(RwState *s, void *p, size_t n) { (void)p; (void)n; s->failed = 1; }
#endif

int xbp_replay_device(int warp);

static u32 call(const char *name, u32 a, u32 b, u32 d)
{
    XbCpu cpu = {0};
    u32 result = ~0u;
    cpu.esp = 0x100000;
    wr32(cpu.esp + 4, a);
    wr32(cpu.esp + 8, b);
    wr32(cpu.esp + 12, d);
    assert(xbp_d3d_call(name, &cpu, &result));
    return result;
}

static u32 color(u32 surface)
{
    const u32 buffer = 0x200000;
    wr32(buffer + (240 * 640 + 320) * 4, 0);
    xbp_gpu_readback(surface, buffer, 640 * 4);
    return rd32(buffer + (240 * 640 + 320) * 4);
}

static void test_upload(void)
{
    XbCpu cpu = {0};
    const u32 stack = 0x100000, rect = 0x110000, src = 0x500000, dst = 0x400000;
    u32 surf = xbp_surface_new(64, 32, 0x1f);
    u32 args[] = {surf, 0, 0, src, 0x19, 64, 0, rect, 1, 0};
    cpu.esp = stack;
    cpu.eax = ~0u;
    memcpy(xbp_ram(stack + 4, sizeof args), args, sizeof args);
    wr32(surf + 4, dst);
    wr32(surf + 16, 63 | (31 << 12));
    wr32(rect, 0); wr32(rect + 4, 0); wr32(rect + 8, 63); wr32(rect + 12, 32);
    for (u32 i = 0; i < 2048; ++i) wr8(src + i, (u8)i);
    assert(!xbp_upload_a8(&cpu)); /* cropped */
    wr32(rect + 8, 64);
    wr32(stack + 16, XBP_KSEG | dst);
    assert(!xbp_upload_a8(&cpu)); /* aliases */
    wr32(stack + 16, src);
    assert(cpu.esp == stack && cpu.eax == ~0u);
    assert(xbp_upload_a8(&cpu) && cpu.esp == stack + 44 && !cpu.eax);
    assert(!memcmp(xbp_ram(src, 2048), xbp_ram(XBP_KSEG | dst, 2048), 2048));
}

static void test_front(void)
{
    u32 out = 0x120000;
    const u32 green = 0xff00ff00, red = 0xffff0000;
    xbp_gpu_clear(0xf3, green, 1, 0);
    xbp_gpu_present();
    xbp_gpu_clear(0xf3, red, 1, 0);
    assert(!call("D3DDevice_GetPersistedSurface2", 0, 0, 0));
    assert(!call("D3DDevice_PersistDisplay", 0, 0, 0));
    assert(!call("D3DDevice_GetBackBuffer", ~0u, 0, out));
    u32 front = rd32(out);
    assert(front && front != g_xd.backbuffer);
    assert(color(front) == green && color(g_xd.backbuffer) == red);
    u32 copy = xbp_surface_new(640, 480, 0x1e);
    assert(xbp_gpu_copy_rects(front, 0, 0, copy, 0));
    xbp_gpu_present();
    assert(color(call("D3DDevice_GetBackBuffer2", ~0u, 0, 0)) == red);
    assert(color(call("D3DDevice_GetPersistedSurface2", 0, 0, 0)) == green);
    assert(xbp_gpu_copy_rects(copy, 0, 0, g_xd.backbuffer, 0));
    assert(color(g_xd.backbuffer) == green);
}

static void quad(void)
{
    static const u16 idx[] = {0, 1, 2, 0, 2, 3};
    XbpHv v[4] = {0};
    for (unsigned i = 0; i < 4; ++i) {
        v[i].p[0] = i == 1 || i == 2 ? 0.05f : 0;
        v[i].p[1] = i < 2 ? 0 : -16.0f / 240.0f;
        v[i].p[3] = 1;
        v[i].c = ~0u;
    }
    xbp_d3d_submit(5, v, 4, idx, 6, 1, NULL);
}

static void test_visibility(void)
{
    const u32 out = 0x130000;
    g_xd.cull = g_xd.zenable = 0;
    g_xd.simple[0x17] = 0;
    assert(!call("D3DDevice_BeginVisibilityTest", 0, 0, 0));
    quad();
    assert(!call("D3DDevice_EndVisibilityTest", 2, 0, 0));
    g_xd.rt = xbp_surface_new(64, 64, 0x1e);
    while (call("D3DDevice_GetVisibilityTestResult", 2, out, 0) == 0x88760828u) SwitchToThread();
    assert(rd32(out) == 256);
    g_xd.rt = g_xd.backbuffer;
    wr32(out + 12, ~0u);
    assert(xbp_query_method(0x17c8, 1) && xbp_query_method(0x17cc, 1));
    quad();
    assert(xbp_query_method(0x17cc, 0) && xbp_query_method(0x17d0, 0x01000000 | out));
    while (rd32(out + 12)) xbp_query_poll();
    assert(rd32(out + 8) == 256);
    /* Two 16x16 quads within one query, one fitted into a wider view.
     * At 2x render scale their host widths differ (32 then 24). */
    assert(!call("D3DDevice_BeginVisibilityTest", 0, 0, 0));
    quad();
    xbp_display.horplus = 1;
    g_gfx.wide_k = 4.0f / 3.0f;
    g_gfx.tall_k = 1;
    quad();
    assert(!call("D3DDevice_EndVisibilityTest", 3, 0, 0));
    while (call("D3DDevice_GetVisibilityTestResult", 3, out, 0) == 0x88760828u) SwitchToThread();
    assert(rd32(out) == 512);
}

#ifdef XBP_GPU_REPLAY
static void test_scanout(int independent)
{
    RwState s = {0};
    u32 w, h, w2, h2;
    xbp_gpu_clear(0xf3, 0xff00ff00, 1, 0);
    quad();
    xbp_gpu_present();
    u8 *ref = xbp_passes_read(g_gfx.frame_rtv, &w, &h);
    assert(ref && w && h);
    if (independent) xbp_gpu_clear(0xf3, 0xff0000ff, 1, 0);
    rw_gpu(&s);
    assert(!s.failed && s_gpu[0].scanout.valid == !independent && !!s_gpu[0].frame == independent);
    xbp_gpu_clear(0xf3, 0xffff0000, 1, 0);
    xbp_gpu_present();
    u8 *changed = xbp_passes_read(g_gfx.frame_rtv, &w2, &h2);
    assert(changed && w == w2 && h == h2 && memcmp(changed, ref, w * h * 4u));
    free(changed);
    s.load = 1;
    rw_gpu(&s);
    u8 *got = xbp_passes_read(g_gfx.frame_rtv, &w2, &h2);
    assert(!s.failed && got && w == w2 && h == h2 && !memcmp(got, ref, w * h * 4u));
    if (independent) assert(color(g_xd.backbuffer) == 0xff0000ff);
    free(got);
    free(ref);
    rw_gpu_drop(0);
}
#endif

int xbp_gpu_replay(int argc, char **argv)
{
    assert(argc == 2 && xbp_mem_init() && xbp_replay_device(1));
    xbp_display = (XbpDisplay){1280, 960, 0, (u32)atoi(argv[1]), 1, 0, 0, 0};
    wr32(0x100000 + 24, 0x140000);
    assert(!call("Direct3D_CreateDevice", 0, 0, 0) && xbp_gpu_ready());
    test_upload();
    test_front();
    test_visibility();
#ifdef XBP_GPU_REPLAY
    assert(s_draw_pipeline_bound && !call("D3DDevice_Reset", 0, 0, 0));
    assert(!s_draw_pipeline_bound && !s_constants_valid);
    test_scanout(0);
    test_scanout(1);
#endif
    return 0;
}
