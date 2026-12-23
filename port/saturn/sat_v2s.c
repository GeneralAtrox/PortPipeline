/* VDP2's planes sampled at the output's size (--vdp2-sharp on|off, on unless chosen). With the planes on the GPU
 * (sat_v2p.c) and a VDP1 list the GPU drew at a target larger than the Saturn's screen (High Resolution), ps_v2 runs a
 * second time, one pixel per target pixel, into a stack of the target's size, and ps_comp reads that at its own pixel
 * instead of the Saturn dot's. Each pixel takes the plane dot under its own point: an NBG's scroll and X step carried on
 * inside the dot, its line's vertical scroll carried on to the next line's where the two follow one step (else the
 * plane's vertical zoom); RBG0's map coordinates (sat_vdp2_rot.c, kept to 1/256 of a dot) carried on to the next dot's
 * and line's, or from the dot before where the next jumps or is transparent. Texels stay whole, with no filtering: only
 * where their edges fall moves, as the plane's geometry puts them at the target's size. What the Saturn decides per dot
 * stays the dot's: windows, line colour, the back screen, transparency from the coefficient table, priorities and colour
 * calculation. The 1x pass still fills sat_frame (sat_v2p.c), so readers, checks and hashes are unchanged.
 *
 * Nearest existing: sat_v2p.c (the same pass at the Saturn's resolution); this holds only the larger stack and RBG0's
 * fine coordinates, to keep that file to one job. */
#include <stdlib.h>
#include <string.h>
#include "sat.h"
#include "sat_sys.h"
#include "sat_vdp.h"
#include "sat_gpu.h"
#include "sat_display.h"
#include "sat_v2s.h"
#include "sat_game.h"

int sat_v2s_live;
s32 sat_v2s_rot[SAT_MAX_W * SAT_MAX_H * 2];
static s32 g_rsh[SAT_MAX_W * SAT_MAX_H * 2];
static int g_off, g_fail, g_rok;
static u32 g_w, g_h, g_rk, g_pics, g_rups;
static ID3D11Texture2D *g_stk, *g_rot;
static ID3D11ShaderResourceView *g_stk_v, *g_rot_v;
static ID3D11RenderTargetView *g_rtv;

/* the switches of the planes on the GPU (sat_v2p.c's): --vdp2 0 soft, 1 gpu, 2 check; game.json "gpu" or "resolution" */
#ifdef SAT_VDP2_GPU
int sat_v2p_mode = 1;
#else
int sat_v2p_mode;
#endif
int sat_v2p_plant, sat_v2p_sync_on, sat_v2p_auto;
static int g_given;

int sat_v2p_option(const char *a, const char *v)
{
    if (!strcmp(a, "--vdp2")) g_given = 1, sat_v2p_mode = !strcmp(v, "check") ? 2 : !strcmp(v, "gpu") ? 1 : 0;
    else if (!strcmp(a, "--vdp2-plant")) sat_v2p_plant = atoi(v);
    else if (!strcmp(a, "--vdp2-sync")) sat_v2p_sync_on = !strcmp(v, "1") || !strcmp(v, "on");
    else if (!strcmp(a, "--vdp2-sharp")) g_off = !strcmp(v, "off") || !strcmp(v, "0");
    else return 0;
    return 2;
}

int sat_v2p_wanted(void) { return sat_v2p_mode != 0; }
/* the menu panel is mixed by ps_comp (sat_v2g.c) rather than the presenter: planes on the GPU, VDP1's mesh at the target's own pixel */
int sat_v2p_panel(void) { return sat_v2p_mode == 1 && sat_v1g_mesh_fine() && (!sat_v2p_auto || sat_display.resolution); }

void sat_v2p_play_start(int play_run) /* game.json vdp2 "resolution": on in a play run with no --vdp2, while High Resolution is on */
{
#ifdef SAT_VDP2_RES
    if (g_given || !play_run) return;
    sat_v2p_mode = sat_v2p_auto = 1;
    port_log("vdp2 planes: game.json vdp2 \"resolution\": composed on the GPU at the picture's size while High Resolution is on\n");
#else
    (void)play_run, (void)g_given;
#endif
}

/* this picture is sampled at the target's size: the planes on the GPU, the sprite from the GPU's target, and that larger */
int sat_v2s_wanted(u32 ww, u32 h)
{
    return !g_off && !g_fail && sat_v2g_v1() && ((u32)sat_gpu_lox((int)ww) != ww || (u32)sat_gpu_loy((int)h) != h);
}

/* the stack at w x h (made again when the size changes) and its view; NULL if it cannot be made */
ID3D11RenderTargetView *sat_v2s_target(u32 w, u32 h)
{
    D3D11_TEXTURE2D_DESC d;
    if (g_stk && g_w == w && g_h == h) return g_rtv;
    if (g_rtv) ID3D11RenderTargetView_Release(g_rtv), g_rtv = NULL;
    if (g_stk_v) ID3D11ShaderResourceView_Release(g_stk_v), g_stk_v = NULL;
    if (g_stk) ID3D11Texture2D_Release(g_stk), g_stk = NULL;
    memset(&d, 0, sizeof d);
    d.Width = w, d.Height = h, d.MipLevels = d.ArraySize = 1, d.Format = DXGI_FORMAT_R32G32B32A32_UINT, d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT, d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_stk)) ||
        FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)g_stk, NULL, &g_stk_v)) ||
        FAILED(ID3D11Device_CreateRenderTargetView(g_gfx.dev, (ID3D11Resource *)g_stk, NULL, &g_rtv))) {
        port_log("vdp2 sharp: no %ux%u stack; the planes stay at the Saturn's resolution\n", w, h);
        g_fail = 1;
        return NULL;
    }
    g_w = w, g_h = h;
    port_log("vdp2 sharp: the planes sampled at %ux%u\n", w, h);
    return g_rtv;
}

ID3D11ShaderResourceView *sat_v2s_srv(void) { return g_stk_v; }

/* RBG0's fine coordinates of this picture (ww x h dots), uploaded when they changed; their view for t13 */
ID3D11ShaderResourceView *sat_v2s_rot_view(u32 ww, u32 h, int rbg)
{
    D3D11_TEXTURE2D_DESC d;
    D3D11_BOX b = {0, 0, 0, ww, h, 1};
    size_t n = (size_t)ww * h * 8u;
    g_pics++;
    if (!g_rot) {
        memset(&d, 0, sizeof d);
        d.Width = SAT_MAX_W, d.Height = SAT_MAX_H, d.MipLevels = d.ArraySize = 1, d.Format = DXGI_FORMAT_R32G32_SINT, d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT, d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_rot)) ||
            FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)g_rot, NULL, &g_rot_v))) return NULL;
    }
    if (rbg && (!g_rok || g_rk != (ww << 16 | h) || memcmp(g_rsh, sat_v2s_rot, n))) {
        ID3D11DeviceContext_UpdateSubresource(g_gfx.ctx, (ID3D11Resource *)g_rot, 0, &b, sat_v2s_rot, ww * 8u, 0);
        memcpy(g_rsh, sat_v2s_rot, n), g_rok = 1, g_rk = ww << 16 | h, g_rups++;
    }
    return g_rot_v;
}

void sat_v2s_report(void)
{
    if (g_pics) port_log("vdp2 sharp: %u pictures' planes sampled at the target's size (%ux%u), RBG0's fine coordinates uploaded %u times\n", g_pics, g_w, g_h, g_rups);
}
