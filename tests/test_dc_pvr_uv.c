/* The actual run builder over a line of 256-square mipmapped VQ glyphs. */
#include <float.h>
#include <stdlib.h>
#include "pvr_pipeline.h"
#include "uv_clamp.h"

GfxState g_gfx;
int g_pvr_rtt;
static u32 pack;
u32 pvr_tex_pack_mode(ID3D11ShaderResourceView *srv) { (void)srv; return pack; }
f32 port_widescreen(void) { return g_gfx.wide_k; }
f32 port_tallscreen(void) { return g_gfx.tall_k; }
void port_exit(const char *why, int code) { (void)why; exit(code); }

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "bad bounds at %d: %s\n", __LINE__, #x); return 1; } } while (0)
#define TSP ((1u << 13) | (4u << 8) | 45u)
static PvrScene scene;
static PvrBatch batch;
static PvrVtx v[60];
static u32 count;

static void glyph(u32 n, float u, float width, float size)
{
    for (u32 k = 0; k < 6u; k++) {
        float x = (float)(k == 1 || k == 4 || k == 5), y = (float)(k == 2 || k == 3 || k == 5);
        v[6*n+k] = (PvrVtx){16.0f*n + width*x, 16*y, 1, (u + size*x)/256, (32+16*y)/256, 0, 0, 0};
    }
}

static const PvrUvRun *runs(void)
{
    ID3D11ShaderResourceView *srv = (ID3D11ShaderResourceView *)&batch;
    return pvr_uv_runs(&scene, &srv, &count);
}

static int plain(void)
{
    const PvrUvRun *r = runs();
    return count == 1 && r->count == batch.count && r->lim[0] == -FLT_MAX && r->lim[1] == -FLT_MAX &&
           r->lim[2] == FLT_MAX && r->lim[3] == FLT_MAX;
}

int main(void)
{
    const PvrUvRun *r;
    scene.vtx = v;
    scene.batch = &batch;
    scene.nbatch = 1;
    batch.tcw = 0xc0000000u;
    batch.tsp = TSP;
    batch.count = 60;
    for (u32 i = 0; i < 10; i++) glyph(i, 24.0f*i, 16, 16);
    g_gfx.wide_k = g_gfx.tall_k = 1;
    g_gfx.draw_w = 640; g_gfx.draw_h = 480;
    CHECK(plain());
    g_gfx.draw_w = 2560; g_gfx.draw_h = 1600; g_gfx.wide_k = 1.2f;
    g_pvr_rtt = 1; CHECK(plain()); g_pvr_rtt = 0;
    r = runs();
    CHECK(count == 10);
    for (u32 i = 0; i < count; i++) {
        CHECK(r[i].first == i*6 && r[i].count == 6);
        CHECK(r[i].lim[0] == (24*i+.5f)/256 && r[i].lim[2] == (24*i+15.5f)/256);
        CHECK(r[i].lim[1] == 32.5f/256 && r[i].lim[3] == 47.5f/256);
    }
    v[8].z = 2;
    r = runs();
    CHECK(count == 10 && r[1].lim[0] == -FLT_MAX && r[2].lim[0] == 48.5f/256);
    glyph(1, 16, 16, 16);
    batch.count = 12;
    r = runs();
    CHECK(count == 2 && r[0].lim[2] == UV_OPEN && r[1].lim[0] == -UV_OPEN);
    batch.count = 6;
    glyph(0, 1.5f, 16, 15);
    r = runs();
    CHECK(r->lim[0] == 1.5f/256 && r->lim[2] == 16.5f/256);
    for (u32 mode = 0; mode < 4; mode++) {
        batch.tsp = (TSP & ~(3u << 13)) | (mode << 13);
        CHECK(plain() == (mode != 1));
    }
    batch.tsp = TSP;
    g_gfx.aniso = 4; CHECK(plain()); g_gfx.aniso = 0;
    pack = 1; CHECK(plain()); pack = 0;
    glyph(0, 0, 16, 56); CHECK(plain()); /* 56 < 64, but > 53.33 actual pixels */
    batch.tsp = TSP - (3u << 8); CHECK(plain());
    glyph(0, 0, 16, 32); CHECK(!plain());
    batch.tsp = TSP + (4u << 8); CHECK(plain());
    batch.tsp = TSP - (4u << 8); CHECK(!plain());
    v[0].u = -.00001f; CHECK(plain());
    glyph(0, 250, 16, 16); CHECK(plain());
    glyph(0, 0, 16, 16); v[4].z = .5f; CHECK(plain());
    v[4].z = 1; v[1].x += 2; CHECK(plain());
    batch.count = 3; CHECK(plain());
    return 0;
}
