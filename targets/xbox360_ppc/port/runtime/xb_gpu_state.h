/* Depth on (the default since 2026-11-07; "XB_DEPTH=1" in the comments means this): depth testing and writing as the game's render states ask
 * (xb_gpu_draw.h depth_for_draw, comparisons mirrored under an upside-down viewport depth range) and their cull mode (raster_for_draw), draws with no
 * pixel shader made as depth-only passes with colour masked, the depth surface bound at its target's size and partial depth/stencil clears drawn.
 * XB_DEPTH=0: every draw with depth off and no culling, as before 2026-11-07 */
/* XB_DRAW_FAST=0 (a comparison switch) turns off the draw path's shortcuts: a draw that can change nothing left before its vertices are read
 * (xb_gpu_draw_nothing), an indexed draw's vertices gathered only when they must be converted (xb_d3d_vtx.h s_lazy) and the host's vertex buffer kept
 * with the converted vertices (xb_gpu_draw_kept). Too Human's main menu draws about 870 times a frame with 1.1 million vertices, a third of the draws
 * with no pixel shader and z off; each frame read, hashed and uploaded all of them again (MAGNUS, 2026-11-09: the render thread's whole second) */
int xb_draw_fast(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_DRAW_FAST"); on = !(e && e[0] == '0'); }
    return on;
}

int xb_depth_on(void)
{
    static int on = -1, alt;
    if (on < 0) {
        const char *e = getenv("XB_DEPTH"), *a = getenv("XB_DEPTH_ALT");
        on = !(e && e[0] == '0');
        alt = a ? atoi(a) : 0;
    }
    /* XB_DEPTH_ALT=n, a diagnostic: depth on for n frames, off for the next n, and so on, so one run sets the same moments side by side with the
     * switch off and on (a real-clock run never repeats its frames) */
    return on && (alt <= 0 || !((xb_frame_number() / (unsigned)alt) & 1u));
}

/* XB_DEPTH_LOG=n, a diagnostic: every draw and clear of frames n and n+5 in the log with its depth state (with XB_DEPTH_ALT=5 one frame with
 * depth on and one with it off) */
static int zlog_frame(void)
{
    static int at = -2;
    unsigned f;
    if (at == -2) { const char *e = getenv("XB_DEPTH_LOG"); at = e ? atoi(e) : -1; }
    if (at < 0) return 0;
    f = xb_frame_number();
    return f == (unsigned)at || f == (unsigned)at + 5u;
}

int xb_cube_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_CUBE"); on = !(e && e[0] == '0'); }
    return on;
}

void xb_gpu_upload(XbHostTex *t, const void *rgba, unsigned pitch)
{
    ID3D11DeviceContext_UpdateSubresource(s_ctx, t->vol ? (ID3D11Resource *)t->vol : (ID3D11Resource *)t->tex, 0, 0, rgba, pitch, pitch * t->h);
}
#include "xb_gpu_vol.h"   /* xb_gpu_tex_volume */

unsigned xb_gpu_tex_w(const XbHostTex *t) { return t->w; }
unsigned xb_gpu_tex_h(const XbHostTex *t) { return t->h; }
unsigned xb_gpu_scaled_w(unsigned w) { return w == s_game_w ? s_tgt_w : (unsigned)(w * s_scale + 0.5f); }

void xb_gpu_bind_target(unsigned i, XbHostTex *t) { s_target[i & 3] = t; }
void xb_gpu_target_bias(unsigned i, int exp_bias) { s_target_bias[i & 3] = exp_bias; }
void xb_gpu_target_format(unsigned i, int fmt) { s_target_fmt[i & 3] = fmt; }

/* What render target 0's guest format holds of a pixel shader's colour, for the converted shader's epilogue (xb_at.w, tools/shader_convert.py):
 * 1 the fixed-point formats 8_8_8_8, 8_8_8_8_GAMMA and 2_10_10_10 (0, 1, 2), each channel 0..1; 2 the 7e3 float 2_10_10_10_FLOAT (3, 12), colour
 * 0..31.875 and a two-bit alpha; 3 the 16-bit fixed 16_16 and 16_16_16_16 (4, 5), -32..32; 0 a float format, unknown or XB_RT_CLAMP=0, kept as drawn.
 * Mode 4 uses the same 7e3 colour range as 2 but passes continuous alpha to the blend unit. Rounding SRC_ALPHA
 * before blending reduced fog, particles and other translucent layers to four opacity levels. Pack alpha at resolve.
 * The host holds every target as 16-bit float, so without it a colour the console clamps went on growing: Too Human draws its scene into 7e3
 * targets and its post passes into 8_8_8_8 ones (the user's log of 2026-11-12) */
static float target_clamp_mode(void)
{
    static int on = -1;
    int f = s_target_fmt[0];
    if (on < 0) { const char *e = getenv("XB_RT_CLAMP"); on = !(e && e[0] == '0'); }
    if (!on) return 0.0f;
    if (f == 3 || f == 12) return xb_rs(60) ? 4.0f : 2.0f;
    return f == 0 || f == 1 || f == 2 ? 1.0f : f == 4 || f == 5 ? 3.0f : 0.0f;
}
void xb_gpu_bind_depth(XbHostTex *t) { s_depth = t; }
/* The submission path has just resolved this slot, including a possible reuse of a
 * texture header with a new view. Track decoded inputs even on texture memo hits. */
static u32 s_dirty_tex, s_dirty_sampler, s_dirty_kit, s_stacked;
static ID3D11ShaderResourceView *s_view_seen[XB_TEX_SLOTS];
static u32 s_fetch_seen[XB_TEX_SLOTS][3], s_channels[XB_TEX_SLOTS];
void xb_gpu_bind_texture(unsigned i, XbHostTex *t, u32 guest)
{
    u32 bit = 1u << i;
    u32 channels = t ? (xb_tex_gamma[i] & 15u) | ((xb_tex_bias[i] & 15u) << 4) : 0;
    ID3D11ShaderResourceView *view = t ? t->srv : NULL;
    if (s_view_seen[i] != view || s_tex[i] != t || (t && t->stack) || (s_stacked & bit)) {
        s_dirty_tex |= bit, s_view_seen[i] = view;
        if (t && t->stack) s_stacked |= bit;
        else s_stacked &= ~bit;
    }
    if ((s_tex[i] == NULL) != (t == NULL) || (t && memcmp(s_fetch_seen[i], xb_slot_fetch_w05[i], sizeof s_fetch_seen[i]))) {
        memcpy(s_fetch_seen[i], xb_slot_fetch_w05[i], sizeof s_fetch_seen[i]);
        s_dirty_sampler |= bit;
    }
    if (channels != s_channels[i]) s_channels[i] = channels, s_dirty_kit |= bit;
    s_tex[i] = t;
    s_tex_guest[i] = guest;
}

/* rr[2i] = red base, red delta, green base, green delta of entry i; rr[2i + 1] = blue base, blue delta (10-bit, as floats) */
void xb_gpu_gamma_ramp(const u32 *pairs)
{
    unsigned i, ch;
    u32 sum = 0x811c9dc5u;
    static int made;
    s_ramp_on = pairs != 0;
    if (!pairs) return;
    for (i = 0; i < 384; i++) sum = (sum ^ pairs[i]) * 0x01000193u;
    if (made && sum == s_ramp_sum) return;
    made = 1, s_ramp_sum = sum;
    for (i = 0; i < 128; i++)
        for (ch = 0; ch < 3; ch++) {
            float *e = &s_ramp[2 * i + (ch == 2)][ch == 1 ? 2 : 0];
            e[0] = (float)((pairs[ch * 128 + i] >> 22) & 1023u);
            e[1] = (float)((pairs[ch * 128 + i] >> 6) & 1023u);
        }
    s_ramp_dirty = 1;
}
void xb_gpu_bind_shaders(u32 vs_container, u32 ps_container) { s_vs_addr = vs_container; s_ps_addr = ps_container; }
void xb_gpu_viewport(float x, float y, float w, float h, float zmin, float zmax)
{
    s_vp.x = x; s_vp.y = y; s_vp.w = w; s_vp.h = h; s_vp.zmin = zmin; s_vp.zmax = zmax;
}
void xb_gpu_game_size(unsigned w, unsigned h) { s_game_w = w; s_game_h = h; }

/* The depth surface to bind with render target 0. Direct3D 11 takes a depth view only of its colour targets' size, and refuses the whole bind
 * otherwise (the draws then go to the targets bound before). Off, the game's own surface as before (a pair of other sizes is logged). With
 * XB_DEPTH=1 a depth surface bound with a target of another size gets a host depth texture of the target's size in its chain of shapes */
static XbHostTex *depth_tex(void)
{
    XbHostTex *d = s_depth, *a;
    unsigned w, h;
    if (!d || !d->dsv || !s_target[0] || (s_target[0]->w == d->w && s_target[0]->h == d->h)) return d && d->dsv ? d : 0;
    w = s_target[0]->w, h = s_target[0]->h;
    if (!xb_depth_on()) {
        static int said;
        if (said++ < 4) port_log("d3d target %ux%u bound with a depth surface %ux%u: Direct3D 11 refuses the pair (depth on gives the depth a texture of the target's size)\n", w, h, d->w, d->h);
        return d;
    }
    for (a = d->alt; a; a = a->alt)
        if (a->depth && a->dsv && a->w == w && a->h == h) return a;
    {
        D3D11_TEXTURE2D_DESC td;
        D3D11_DEPTH_STENCIL_VIEW_DESC dv;
        static int said;
        a = (XbHostTex *)calloc(1, sizeof *a);
        if (!a) xb_stop("d3d_host", "no memory for a depth texture", w);
        memset(&td, 0, sizeof td);
        td.Width = a->w = w;
        td.Height = a->h = h;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R24G8_TYPELESS;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(ID3D11Device_CreateTexture2D(s_dev, &td, 0, &a->tex))) xb_stop("d3d_host", "a depth texture of the target's size was not made", w);
        memset(&dv, 0, sizeof dv);
        dv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        ID3D11Device_CreateDepthStencilView(s_dev, (ID3D11Resource *)a->tex, &dv, &a->dsv);
        depth_srv(a);
        a->format = d->format, a->depth = 1;
        a->alt = d->alt, d->alt = a;
        if (said++ < 8) port_log("d3d depth surface %ux%u bound with a %ux%u target: a host depth texture of the target's size beside it\n", d->w, d->h, w, h);
        return a;
    }
}
