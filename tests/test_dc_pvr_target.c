/* Device-only smoke test. Supply a known offscreen clear in place of a parsed
 * scene and exercise real D3D11 allocation, staging, readback and cleanup. */
#include <stdlib.h>
#include <string.h>
#include "pvr_pipeline.h"
#include "pvr_rtt.h"
#include "platform.h"
#pragma comment(lib, "d3d11.lib")

#define CHECK(e) do { if (!(e)) { fprintf(stderr, "failed at %d: %s\n", __LINE__, #e); exit(1); } } while (0)
GfxState g_gfx;
PvrState g_pvr;
ID3D11DepthStencilView *g_pvr_dsv;
int g_work_on, g_pvr_capture_request;
u32 port_vblank_count(void) { return 1; }
int pvr_gpu_pack_sha256(const u8 *data, u32 n, char hex[65])
{
    (void)data; (void)n; (void)hex;
    CHECK(0);
    return 0;
}
u64 g_work_now[WC_N];
static u8 memory[PVRX_VRAM_SIZE];
static int locks, syncs, draws, writes, fail;
void port_log(const char *fmt, ...) { (void)fmt; CHECK(fail); }
void port_vram_sync(void) { syncs++; }
void gfx_lock(void) { CHECK(!locks); locks++; }
void gfx_unlock(void) { locks--; CHECK(!locks); }
void pvr_set_clip(u32 x, u32 y, u32 x1, u32 y1)
{
    g_pvr.clip[0] = x;
    g_pvr.clip[1] = y;
    g_pvr.clip[2] = x1;
    g_pvr.clip[3] = y1;
}
u8 *pvr_vram(void) { return memory; }
void pvr_vram_written(u32 at, u32 n)
{
    CHECK(at == 1024 + 2 && n == 1024*510 + 1020 && memory[at+1] == 0xf8);
    writes++;
}

int pvr_draw_texture_scene(const PvrPass *pass)
{
    const float red[4] = {1, 0, 0, 1};
    CHECK(locks && syncs == draws+1 && pass && g_pvr_rtt && g_pvr_dsv);
    CHECK(g_gfx.headless && !g_gfx.frame && g_gfx.draw && g_gfx.draw_rtv);
    CHECK(g_gfx.draw_w == 511 && g_gfx.draw_h == 512 && g_gfx.wide_k == 1 && g_gfx.tall_k == 1);
    CHECK(g_pvr.clip[0] == 1 && g_pvr.clip[1] == 1 && g_pvr.clip[2] == 510 && g_pvr.clip[3] == 511);
    draws++;
    if (fail) return 0;
    ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, g_gfx.draw_rtv, red);
    return 1;
}

int main(void)
{
    PvrTarget t = {PVR_FB_TEXTURE, 1, 1024, 0, 0, 511, 511};
    PvrPass pass = {0};
    if (FAILED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
                                 &g_gfx.dev, NULL, &g_gfx.ctx))) return 77;
    g_gfx.warp = g_gfx.headless = 1;
    g_gfx.draw_w = g_gfx.frame_w = 2560;
    g_gfx.draw_h = g_gfx.frame_h = 1600;
    g_gfx.wide_k = 1.2f;
    g_gfx.frames = 7;
    GfxState before = g_gfx;
    pvr_set_clip(1, 1, 510, 639);
    pvr_target_clip(&t);
    memset(memory, 0x55, 1024*513);
    for (fail = 0; fail <= 1; fail++) {
        CHECK(pvr_render_texture(&pass, &t) == !fail);
        CHECK(!memcmp(&g_gfx, &before, sizeof before) && g_pvr.clip[3] == 639);
        CHECK(writes == 1 && !g_pvr_dsv && !g_pvr_rtt && !locks);
    }
    CHECK(draws == 2 && syncs == 2);
    for (u32 y = 0; y < 513; y++)
        for (u32 x = 0; x < 512; x++) {
            u32 i = y*1024+x*2;
            CHECK((memory[i] | (memory[i+1] << 8)) == (y && y < 512 && x && x < 511 ? 0xf800 : 0x5555));
        }
    ID3D11DeviceContext_Release(g_gfx.ctx);
    ID3D11Device_Release(g_gfx.dev);
    return 0;
}
