/* Opening Sprite2D draws: one CI4 card followed by grey bands revealing each line.
 * Match image + palette, the orthographic quad and TEV order, never a frame number. */
#include <math.h>
#include <string.h>
#include "gc_gx_display.h"
#include "port_addon.h"
#include "renderer.h"

enum { OWNER = 3 };
typedef struct Narration {
    void *renderer;
    int pending, failed;
    f32 alpha[5];
} Narration;
static Narration state;

static void reset(void)
{
    state.pending = 0;
    memset(state.alpha, 0, sizeof state.alpha);
}

static int sprite(u64 key, const GxVtx *v, u32 n, void *ctx)
{
    /* GX hashes the entire mip chain in play now. Older builds and base-only
     * uploads report the level-zero key. Both include the English palette. */
    const int card = key == 0x41a178bfb506133cull || key == 0xad47744cd7a4b7a1ull;
    const u64 mask = 0x3bdadc312720e54aull;
    Narration *s = ctx;
    if ((!card && (key != mask || !s->pending)) || s->failed || n != 4 ||
        !g_gx.xf[0x1026] || (g_gx.bp[0x28] & 0xfffu) != 0x40u) return 0;
    for (unsigned i = 0; i < n; ++i) {
        if (fabsf(v[i].pos[0] - (i < 2 ? -1.1f : 1.1f)) > 0.002f ||
            v[i].pos[3] != 1 || v[i].pos[1] != v[i & 1].pos[1] ||
            memcmp(v[i].col[0], v[0].col[0], 4)) return 0;
    }
    f32 top = (1 - v[0].pos[1]) * 240, bottom = (1 - v[1].pos[1]) * 240;
    f32 opacity = (f32)v[0].col[0][3] / 255;
    if (card) {
        u32 rect[4];
        if (fabsf(top) > 1 || fabsf(bottom - 480) > 1 || g_gx.bp[0x88] != 0x87fdff) return 0;
        gfx_screen_rect(g_gfx.frame_w, g_gfx.frame_h, g_gfx.wide_k, g_gfx.tall_k, rect);
        if (!narration_prepare(s->renderer, g_gfx.frame_rtv, rect)) {
            port_log("Vector narration unavailable at this size, retaining bitmap\n");
            s->failed = 1;
            return 0;
        }
        for (unsigned i = 0; i < 5; ++i) s->alpha[i] = opacity;
        s->pending = 1;
        return 1;
    }
    /* Sample inside the ink. Keep the actual masks on the display to preserve
     * the background as it fades into the sky. */
    static const f32 sample[] = {108, 168, 228, 324, 384};
    for (unsigned i = 0; i < 5; ++i)
        if (sample[i] >= top && sample[i] < bottom) s->alpha[i] *= 1 - opacity;
    return 0;
}

static void draw(ID3D11Device *dev, ID3D11DeviceContext *c, ID3D11RenderTargetView *rt, const u32 rect[4], void *ctx)
{
    Narration *s = ctx;
    (void)dev;
    if (!s->pending) return;
    if (!narration_render(s->renderer, c, rt, rect, s->alpha)) {
        port_log("Vector narration draw failed, restoring bitmap on subsequent frames\n");
        s->failed = 1;
    }
    reset();
}

static void stop(void)
{
    gx_display_remove(OWNER);
    narration_destroy(state.renderer);
    memset(&state, 0, sizeof state);
}

static int start(void)
{
    state.renderer = narration_create(g_gfx.dev);
    if (!state.renderer) return 0;
    if (gx_overlay_register(OWNER, draw, sprite, &state)) return 1;
    stop();
    return 0;
}

const PortAddon skies_vector_narration = {
    "skies_vector_narration", "Vector &Narration", "Draw the English opening narration at display resolution.",
    "Display", 1, PORT_ADDON_LIVE, gc_display_available, start, stop, reset
};
