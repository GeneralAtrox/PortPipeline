/* Synchronous capture of the port's frame and intermediate D3D11 targets.
 * Nearest existing: pass_dump.h uses renderer-specific frame counters and
 * file names. Here draws belong to the upcoming guest vertical blank. */
#include <stdlib.h>
#include "present.h"
#include "frame_capture.h"
#include "scene_host.h"
#include "qa_export.h"

typedef struct Shot {
    ID3D11Texture2D *stage, *resolve;
    DXGI_FORMAT format;
    u32 w, h;
} Shot;

static struct {
    ID3D11RenderTargetView *rt;
    ID3D11BlendState *blend;
    ID3D11PixelShader *shader;
    Shot last;
    FILE *file;
    char path[260];
    u32 passes, draws;
    int failed;
} pass;

static void release(Shot *s)
{
    if (s->stage) ID3D11Texture2D_Release(s->stage);
    if (s->resolve) ID3D11Texture2D_Release(s->resolve);
    memset(s, 0, sizeof *s);
}

/* Keep only the latest GPU copy in a run. Map it once, when the state
 * changes, even if the renderer has already cleared or rebound the target. */
static int snapshot(Shot *s, ID3D11Texture2D *tex)
{
    D3D11_TEXTURE2D_DESC d;
    if (!tex) return 0;
    ID3D11Texture2D_GetDesc(tex, &d);
    int ms = d.SampleDesc.Count > 1;
    if (!s->stage) {
        if (d.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS) d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        if (d.Format != DXGI_FORMAT_R8G8B8A8_UNORM && d.Format != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB &&
            d.Format != DXGI_FORMAT_B8G8R8A8_UNORM) return 0;
        s->w = d.Width, s->h = d.Height, s->format = d.Format;
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.BindFlags = d.MiscFlags = d.SampleDesc.Quality = 0;
        if (ms && FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &s->resolve))) return 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &s->stage))) return 0;
    }
    if (ms) {
        ID3D11DeviceContext_ResolveSubresource(g_gfx.ctx, (ID3D11Resource *)s->resolve, 0,
                                              (ID3D11Resource *)tex, 0, s->format);
        tex = s->resolve;
    }
    ID3D11DeviceContext_CopySubresourceRegion(g_gfx.ctx, (ID3D11Resource *)s->stage, 0, 0, 0, 0,
                                             (ID3D11Resource *)tex, 0, NULL);
    return 1;
}

static int write_png(Shot *s, const char *path)
{
    D3D11_MAPPED_SUBRESOURCE m;
    ID3D11Resource *res = (ID3D11Resource *)s->stage;
    if (!res || FAILED(ID3D11DeviceContext_Map(g_gfx.ctx, res, 0, D3D11_MAP_READ, 0, &m))) return 0;
    u8 *rgba = malloc((size_t)s->w * s->h * 4);
    if (rgba) for (u32 y = 0; y < s->h; y++) {
        u8 *row = rgba + (size_t)y * s->w * 4;
        memcpy(row, (u8 *)m.pData + (size_t)y * m.RowPitch, s->w * 4);
        for (u32 x = 0; x < s->w; x++, row += 4) {
            if (s->format == DXGI_FORMAT_B8G8R8A8_UNORM) {
                u8 b = row[0];
                row[0] = row[2], row[2] = b;
            }
            row[3] = 255;
        }
    }
    ID3D11DeviceContext_Unmap(g_gfx.ctx, res, 0);
    int ok = rgba && fcap_write_png(path, s->w, s->h, rgba, s->w * 4);
    free(rgba);
    return ok;
}

static int picture(Shot *s, const char *kind)
{
    char name[32], path[300];
    snprintf(name, sizeof name, "pass_%02u.png", pass.passes);
    snprintf(path, sizeof path, "%s\\%s", pass.path, name);
    if (!write_png(s, path)) return 0;
    fprintf(pass.file, "%s{\"index\":%u,\"kind\":\"%s\",\"file\":\"%s\",\"draws_in_pass\":%u,\"size\":[%u,%u]}",
            pass.passes ? ",\n" : "", pass.passes, kind, name, pass.draws, s->w, s->h);
    pass.passes++;
    return !ferror(pass.file);
}

static int boundary(void)
{
    int ok = !pass.draws || picture(&pass.last, "draws");
    if (pass.rt) ID3D11RenderTargetView_Release(pass.rt);
    if (pass.blend) ID3D11BlendState_Release(pass.blend);
    if (pass.shader) ID3D11PixelShader_Release(pass.shader);
    pass.rt = NULL, pass.blend = NULL, pass.shader = NULL, pass.draws = 0;
    release(&pass.last);
    return ok;
}

int qa_gpu_begin(const char *dir, u32 frame)
{
    char path[300];
    snprintf(pass.path, sizeof pass.path, "%s\\passes\\frame_%06u", dir, frame);
    if (!scene_make_dir(pass.path)) return 0;
    snprintf(path, sizeof path, "%s\\passes.json", pass.path);
    pass.file = port_fopen(path, "wb");
    if (!pass.file) return 0;
    fprintf(pass.file, "{\"schema\":\"phangrade.emu_export.passes.v1\",\"requested_frame_vblank\":%u,"
            "\"start_vblank\":%u,\"end_vblank\":%u,\"passes\":[\n", frame, frame, frame);
    return 1;
}

/* The renderer holds the graphics lock. Like --dump-passes, sample the
 * draw texture after resolve, including lists with zero submissions. */
void qa_gpu_list(const char *kind)
{
    Shot s = {0};
    if (!snapshot(&s, g_gfx.draw) || !picture(&s, kind)) pass.failed = 1;
    release(&s);
    pass.draws = 0;
}

int qa_gpu_draw(void)
{
    if (fcap_list_sink) {
        /* An OIT gather writes UAVs and has no colour RTV to sample. */
        pass.draws++;
        return 1;
    }
    ID3D11RenderTargetView *rt = NULL;
    ID3D11BlendState *blend = NULL;
    ID3D11PixelShader *shader = NULL;
    ID3D11Resource *res = NULL;
    ID3D11DeviceContext_OMGetRenderTargets(g_gfx.ctx, 1, &rt, NULL);
    if (!rt) return 0;
    ID3D11DeviceContext_OMGetBlendState(g_gfx.ctx, &blend, NULL, NULL);
    ID3D11DeviceContext_PSGetShader(g_gfx.ctx, &shader, NULL, NULL);
    int ok = 1;
    if (pass.rt != rt || pass.blend != blend || pass.shader != shader) {
        ok = boundary();
        pass.rt = rt, pass.blend = blend, pass.shader = shader;
    } else {
        ID3D11RenderTargetView_Release(rt);
        if (blend) ID3D11BlendState_Release(blend);
        if (shader) ID3D11PixelShader_Release(shader);
    }
    ID3D11RenderTargetView_GetResource(pass.rt, &res);
    pass.draws++;
    ok = ok && snapshot(&pass.last, (ID3D11Texture2D *)res);
    ID3D11Resource_Release(res);
    return ok;
}

int qa_gpu_finish(const char *dir, u32 frame, int png, int passes)
{
    char path[260];
    Shot s = {0};
    gfx_lock();
    int ok = snapshot(&s, g_gfx.frame);
    if (png) {
        snprintf(path, sizeof path, "%s\\frames\\frame_%06u.png", dir, frame);
        ok = ok && write_png(&s, path);
    }
    if (passes) {
        ok = boundary() && !pass.failed && ok && picture(&s, "present");
        fprintf(pass.file, "],\"complete\":%s}\n", ok ? "true" : "false");
        if (fclose(pass.file)) ok = 0;
    }
    release(&s);
    gfx_unlock();
    return ok;
}
