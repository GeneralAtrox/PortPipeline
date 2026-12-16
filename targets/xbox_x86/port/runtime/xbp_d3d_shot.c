/* Saved frames: --shot-frames N,N,... writes frame N (the Nth D3DDevice_Swap, from 1) as frame_NNNN.png in a shots
 * folder beside the log, read back from the base's frame target, and logs how much of it is not black (a channel over 8
 * of 255) - the proof a picture is drawn.
 * The PNG writer is the base's (frame_capture.h, fcap_write_png).
 *
 * Nearest existing: targets/gamecube_ppc/port/runtime/gc_gx_shot.c (the same proof for the GameCube; shared code would
 * need a base home, which the base owns) - this is its Xbox copy;
 * port/base/native_frame.c's --shot (BMP of a native game's frame). */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xbp_d3d.h"
#include "present.h"
#include "base.h"
#include "frame_capture.h"
#include "path_utf8.h"
#ifndef XBP_GPU_REPLAY
#include "session.h"
#endif

#define MAX_SHOTS 64u
static u32 s_want[MAX_SHOTS], s_nwant;

int xbp_shot_listed(void) { return s_nwant != 0; }

int xbp_shot_option(const char *list)
{
    const char *p = list;
    while (*p && s_nwant < MAX_SHOTS) {
        char *end;
        unsigned long v = strtoul(p, &end, 10);
        if (end == p) break;
        s_want[s_nwant++] = (u32)v;
        p = *end == ',' ? end + 1 : end;
    }
    return s_nwant > 0;
}

/* The frame target as RGBA rows (w x h, 4w bytes a row); NULL if it cannot be read. The caller frees it. */
static u8 *read_frame(u32 *w, u32 *h)
{
    D3D11_TEXTURE2D_DESC d;
    D3D11_MAPPED_SUBRESOURCE m;
    ID3D11Texture2D *st = NULL;
    u8 *out = NULL;
    if (!g_gfx.frame) return NULL;
    ID3D11Texture2D_GetDesc(g_gfx.frame, &d);
    d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d.MiscFlags = 0, d.MipLevels = 1;
    gfx_lock();
    if (SUCCEEDED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &st))) {
        ID3D11DeviceContext_CopySubresourceRegion(g_gfx.ctx, (ID3D11Resource *)st, 0, 0, 0, 0, (ID3D11Resource *)g_gfx.frame, 0, NULL);
        if (SUCCEEDED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)st, 0, D3D11_MAP_READ, 0, &m))) {
            if ((out = (u8 *)malloc((size_t)d.Width * d.Height * 4u)) != NULL)
                for (u32 y = 0; y < d.Height; y++) memcpy(out + (size_t)y * d.Width * 4u, (const u8 *)m.pData + (size_t)y * m.RowPitch, d.Width * 4u);
            ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)st, 0);
        }
        ID3D11Texture2D_Release(st);
    }
    gfx_unlock();
    *w = d.Width, *h = d.Height;
    return out;
}

int rw_shot(u32 frame, const char *label, char *digest)
{
    char dir[600], path[700];
    const char *log = port_log_path(), *slash, *back, *forward;
    u32 w, h, lit = 0;
    u64 sum[3] = {0, 0, 0};
    u8 *px;
    size_t n;
    back = strrchr(log, '\\'), forward = strrchr(log, '/');
    slash = forward && (!back || forward > back) ? forward : back; /* the rightmost of either separator */
    n = slash ? (size_t)(slash - log) + 1u : 0;
    sprintf_s(dir, sizeof dir, "%.*sshots", (int)n, log);
    port_create_directory(dir, NULL);
    sprintf_s(path, sizeof path, "%s\\%s_%04u.png", dir, label, frame);
    if ((px = read_frame(&w, &h)) == NULL) {
        port_log("shot frame %u: the frame could not be read\n", frame);
        return 0;
    }
    for (u32 i = 0; i < w * h; i++) {
        const u8 *p = px + 4u * i;
        lit += p[0] > 8 || p[1] > 8 || p[2] > 8;
        sum[0] += p[0], sum[1] += p[1], sum[2] += p[2];
    }
    for (u32 i = 0; i < w * h; i++) px[4u * i + 3] = 255; /* the picture, not the target alpha */
    int written = fcap_write_png(path, w, h, px, w * 4u);
    port_log("shot frame %u: %s %s, %ux%u, %.1f%% not black, mean colour %u,%u,%u\n", frame, path,
             written ? "written" : "NOT written", w, h, 100.0 * lit / (w * h ? w * h : 1),
             (unsigned)(sum[0] / (w * h)), (unsigned)(sum[1] / (w * h)), (unsigned)(sum[2] / (w * h)));
    if (digest) {
        written = written && xbp_sha256(px, (size_t)w * h * 4u, digest);
#ifndef XBP_GPU_REPLAY
        sprintf_s(path, sizeof path, "%s\\%s_%04u.ptrec", dir, label, frame);
        if (!session_write(path, "xbox rewind")) port_log("rewind: recording unavailable at %u\n", frame);
#endif
    }
    free(px);
    return written;
}

void xbp_shot_frame(u32 frame)
{
    for (u32 i = 0; i < s_nwant; ++i)
        if (s_want[i] == frame) { rw_shot(frame, "frame", NULL); break; }
}
