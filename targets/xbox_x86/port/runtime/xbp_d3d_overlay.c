/* The overlay: D3DDevice_EnableOverlay, UpdateOverlay and GetOverlayUpdateStatus, the NV2A's video scaler. Titles
 * use it to show a decoded movie (a YUY2 surface) without a Swap. As on the hardware (PVIDEO, which xemu draws in its
 * display pass), the overlay is a plane over the shown frame, never part of the back buffer: each presented frame gets
 * the last updated surface, its source rectangle scaled to the destination rectangle, while the overlay is enabled.
 * A later movie with a smaller rectangle therefore shows the title's own frame (its black bars) around it, not the
 * previous movie's pictures. When no Swap came since the last update, as when a movie plays alone, the update ends
 * the frame as a Swap does. The picture is then shown, --shot-frames sees it, and the pads' once-a-frame sampling
 * moves on, so scripted input reaches a movie's skip.
 * Not modelled: the colour key (the overlay covers its rectangle).
 *
 * Nearest existing: xbp_d3d_state.c's D3DDevice_Swap (the same frame end). */
#include <windows.h>
#include <string.h>
#include "xbp_d3d.h"
#include "present.h"
#include "base.h"

static u32 s_enabled, s_updates, s_shown, s_undrawn, s_keyed, s_last = 0xFFFFFFFFu;
static ID3D11ShaderResourceView *s_view;
static u32 s_box[4], s_src[4];

static void keep_view(ID3D11ShaderResourceView *view)
{
    if (view) ID3D11ShaderResourceView_AddRef(view);
    if (s_view) ID3D11ShaderResourceView_Release(s_view);
    s_view = view;
}

/* What the present draws over the frame: the surface, its destination (L T R B, guest pixels; zeros: the screen) and
 * its source rectangle in texels (zeros: all of it) */
void *xbp_overlay_view(u32 box[4], u32 src[4])
{
    if (!s_enabled || !s_view) return NULL;
    memcpy(box, s_box, sizeof s_box);
    memcpy(src, s_src, sizeof s_src);
    return s_view;
}

/* The frame ends, as D3DDevice_Swap ends it */
static void frame_end(XbCpu *c)
{
    g_xd.frames++;
    xbp_interrupts(c, c->esp);
    xbp_gpu_present();
    xbp_shot_frame(g_xd.frames);
    if (g_xd.frames <= 3u || g_xd.frames % 600u == 0) port_log("d3d frame %u: %u draws so far\n", g_xd.frames, g_xd.draws);
    xbp_tick_end();
}

/* D3DDevice_EnableOverlay(Enable) */
static int h_enable(XbCpu *c, u32 *r)
{
    s_enabled = D3A(0) != 0;
    *r = 0;
    return 1;
}

/* D3DDevice_UpdateOverlay(pSurface, SrcRect, DstRect, EnableColorKey, ColorKey) */
static int h_update(XbCpu *c, u32 *r)
{
    u32 surface = D3A(0), src = D3A(1), dst = D3A(2);
    void *srv = surface ? xbp_tex_srv(surface, 0) : NULL;
    s_updates++;
    memset(s_box, 0, sizeof s_box);
    memset(s_src, 0, sizeof s_src);
    if (dst && xbp_ram(dst, 16u))
        for (u32 k = 0; k < 4u; k++) s_box[k] = rd32(dst + 4u * k);
    if (src && xbp_ram(src, 16u))
        for (u32 k = 0; k < 4u; k++) s_src[k] = rd32(src + 4u * k);
    if (surface && !srv) s_undrawn++;
    if (D3A(3)) s_keyed++;
    keep_view((ID3D11ShaderResourceView *)srv);
    if (s_last == g_xd.frames) {
        s_shown++;
        frame_end(c);
    }
    s_last = g_xd.frames;
    *r = 0;
    return 1;
}

/* D3DDevice_GetOverlayUpdateStatus(): the update is always on the screen */
static int h_status(XbCpu *c, u32 *r)
{
    (void)c;
    *r = 1;
    return 1;
}

int xbp_overlay_call(const char *name, XbCpu *c, u32 *ret)
{
    if (!strcmp(name, "D3DDevice_EnableOverlay")) return h_enable(c, ret);
    if (!strcmp(name, "D3DDevice_UpdateOverlay")) return h_update(c, ret);
    if (!strcmp(name, "D3DDevice_GetOverlayUpdateStatus")) return h_status(c, ret);
    return -1;
}

void xbp_overlay_report(void)
{
    if (s_updates)
        port_log("d3d overlay: %u updates, %u shown as frames of their own, %u not drawn, %u with a colour key; %s at the end\n",
                 s_updates, s_shown, s_undrawn, s_keyed, s_enabled ? "enabled" : "disabled");
}

#ifndef XBP_GPU_REPLAY
#include "xbp_rewind_internal.h"
void rw_overlay(RwState *s)
{
    RW(s_enabled); RW(s_last); /* the box and view come back with the next UpdateOverlay */
}
#endif
