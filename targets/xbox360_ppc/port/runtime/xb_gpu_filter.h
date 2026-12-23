/* xb_gpu.c, the host context's state filter and the binding of the targets (one translation unit with it, for its device; here for the 400-line cap) */

/* XB_SET_FILTER (on by default; =0 every draw sets every state, as before): what gpu_draw last set on the host context is kept, and a state is set
 * only when the draw's differs. Each draw set about 15 states (16 samplers and 16 shader resources each time) and mapped the kit's registers; most
 * were the draw before's (gpu_draw and the driver under it, about 15 ms of a 63 ms gameplay frame on MAGNUS, 2026-11-15). The context holds a
 * reference to each bound object, so a pointer the filter kept is the object still bound. Anything else that sets states (the depth
 * rectangles, showing the frame, a device reset) clears the filter, and so does bind_targets when the targets change: the runtime unbinds a
 * shader resource that becomes a target. A resolve restores the outputs, viewport and blend, then notes what it left (XB_RESOLVE_KEEP). XB_SET_FILTER_CHECK=N compares the filter with the context every Nth draw (xb_gpu_draw.h sf_check) */
typedef struct {
    int valid, tgt_valid, blend_valid;
    ID3D11RenderTargetView *rtv[4];
    ID3D11DepthStencilView *dsv;
    D3D11_VIEWPORT vp;
    ID3D11SamplerState *sm[16];
    ID3D11ShaderResourceView *srv[XB_TEX_SLOTS];
#ifdef XB_VERTEX_UPLOAD
    UINT vertex_slots;
    ID3D11SamplerState *vertex_sampler[16];
    ID3D11ShaderResourceView *vertex_view[16];
#endif
    ID3D11RasterizerState *rs;
    ID3D11BlendState *bs;
    float bf[4];
    ID3D11DepthStencilState *ds;
    UINT vcount[6], pcount[3];
    UINT sref, vstride, voffset, ioffset, vfirst[6], pfirst[3];
    ID3D11InputLayout *il;
    ID3D11Buffer *vb, *ib, *vcb[6], *pcb[3];
    ID3D11ShaderResourceView *vp_srv;   /* t19 of the vertex stage (xb_gpu_vpal.h, with vcb[5]) */
    D3D11_PRIMITIVE_TOPOLOGY topo;
    ID3D11VertexShader *vs;
    ID3D11GeometryShader *gs;
    ID3D11PixelShader *ps;
} SetFilter;
static SetFilter s_sf;

static int set_filter_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_SET_FILTER"); on = !(e && e[0] == '0'); }
    return on;
}

void xb_gpu_filter_reset(void) { memset(&s_sf, 0, sizeof s_sf); }

/* A square viewport can be one tile in a rectangular shadow atlas.
 * Its origin and extent must use the same scale as the atlas and clears.
 * Separate square cube faces still use the vertical scale on both axes. */
static float viewport_scale_x(void)
{
    if (s_vp.w != s_vp.h) return s_scale;
    if (!s_target[0] && s_depth && s_depth->w > s_tgt_w && s_depth->w != s_depth->h) return s_scale;
    return s_scale_y;
}
static float s_scene_x = 1.0f, s_view_x = 1.0f;
#ifdef XB_D3D_STATES_3529
static int s_movie_half_pixel;
#endif
static float s_hud_x = 1.0f, s_hud_y = 1.0f;

static float s_matte_scale, s_matte_offset;

static void bind_targets(void)
{
    ID3D11RenderTargetView *rtv[4] = {0, 0, 0, 0};
    D3D11_VIEWPORT vp;
    XbHostTex *dt = depth_tex();
    unsigned i;
    int same;
    for (i = 0; i < 4; i++) rtv[i] = s_target[i] ? s_target[i]->rtv : 0;
    same = set_filter_on() && s_sf.tgt_valid && !memcmp(rtv, s_sf.rtv, sizeof rtv) && (dt ? dt->dsv : 0) == s_sf.dsv;
    if (!same) {
        ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 4, rtv, dt ? dt->dsv : 0);
        s_sf.valid = 0;   /* XB_SET_FILTER: a resource now a target is no longer bound to be read; every draw state is set again */
        memcpy(s_sf.rtv, rtv, sizeof rtv), s_sf.dsv = dt ? dt->dsv : 0, s_sf.tgt_valid = 1;
    }
    {
        static int said;
        if (!said++) port_log("d3d viewport %g %g %g %g, scale %g\n", (double)s_vp.x, (double)s_vp.y, (double)s_vp.w, (double)s_vp.h, (double)s_scale);
    }
    vp.TopLeftX = s_vp.x * viewport_scale_x();
    vp.TopLeftY = s_vp.y * s_scale_y;
    vp.Width = s_vp.w * viewport_scale_x();
    vp.Height = s_vp.h * s_scale_y;
    /* Square colour reductions use the top left of a larger surface. A fractional
     * viewport can miss the last row and column of the rounded resolve. At 1600p
     * SCIV then meters black borders from its 16 -> 4 -> 1 luminance chain. */
    if (s_target[0] && !s_depth && !s_vp.x && !s_vp.y && s_vp.w == s_vp.h && s_vp.w > 0)
        vp.Width = vp.Height = (float)square_texels(s_vp.w);
    if (s_hud_x != 1 || s_hud_y != 1) {
        vp.TopLeftX += vp.Width * (1 - s_hud_x) * 0.5f;
        vp.TopLeftY += vp.Height * (1 - s_hud_y) * 0.5f;
        vp.Width *= s_hud_x;
        vp.Height *= s_hud_y;
    }
#ifdef XB_D3D_STATES_3529
    /* Cancel the movie quad's half-texel offset at the fitted scale.
     * Otherwise a row and column of the scene survive beside the matte. */
    if (s_movie_half_pixel) {
        vp.TopLeftX += 0.5f * vp.Width / s_game_w;
        vp.TopLeftY += 0.5f * vp.Height / s_game_h;
        s_movie_half_pixel = 0;
    }
#endif
#ifdef XB_FIT_SPRITE_VS
    /* D3D9 sprite corners start at -0.5. Anchor them at the fitted edge on D3D11, including the
     * first column inside the 21:9 margin. The title never sets a narrower scissor for this layer. */
    if (s_vs_addr == XB_FIT_SPRITE_VS && (s_hud_x != 1 || s_hud_y != 1)) {
        vp.TopLeftX += 0.5f * vp.Width / s_game_w;
        vp.TopLeftY += 0.5f * vp.Height / s_game_h;
    }
#endif
    if (s_view_x != 1) {
        vp.TopLeftX += vp.Width * (1 - s_view_x) * 0.5f;
        vp.Width *= s_view_x;
        s_view_x = 1;
    }
    if (s_matte_scale) {
        vp.TopLeftY += vp.Height * s_matte_offset;
        vp.Height *= s_matte_scale;
        s_matte_scale = 0;
    }
    vp.MinDepth = s_vp.zmin;
    vp.MaxDepth = s_vp.zmax;
    /* Too Human sets its viewports with the depth range 1..0. The host refuses a viewport whose least depth is above its greatest and keeps the one before it, so
     * every such draw went into whatever viewport the last frame shown, resolve or depth clear had left: the whole target, 1280x720, until the window was made
     * larger, and then the frame's 2560x1440, which drew the top-left quarter at twice the size (the maximise zoom, 2026-11-09; read back at the draws
     * 2026-11-11). The range those left was always 0..1, which the mirrored z comparisons (xb_gpu_draw.h) stand on, so that is the range given here.
     * XB_VP_VALID=0 is the behaviour before */
    if (vp.MinDepth > vp.MaxDepth) {
        static int valid = -1;
        if (valid < 0) { const char *e = getenv("XB_VP_VALID"); valid = !(e && e[0] == '0'); }
        if (valid) vp.MinDepth = 0, vp.MaxDepth = 1;
    }
    if (!same || memcmp(&vp, &s_sf.vp, sizeof vp)) ID3D11DeviceContext_RSSetViewports(s_ctx, 1, &vp), s_sf.vp = vp;
    if (s_resize_trace > 0) {   /* XB_RESIZE_AT's trace: each change of what is bound */
        static unsigned tw, th;
        static float vw, vh;
        unsigned w0 = s_target[0] ? s_target[0]->w : 0, h0 = s_target[0] ? s_target[0]->h : 0;
        if (w0 != tw || h0 != th || vp.Width != vw || vp.Height != vh) {
            tw = w0, th = h0, vw = vp.Width, vh = vp.Height, s_resize_trace--;
            port_log("resize trace: target %ux%u, viewport %g %g %gx%g (game %gx%g), scale %g, frame %u\n", w0, h0, (double)vp.TopLeftX, (double)vp.TopLeftY, (double)vw, (double)vh, (double)s_vp.w, (double)s_vp.h, (double)s_scale, s_frames);
        }
    }
    {   /* XB_VP_LOG=n, a diagnostic: after n binds, each change of the host target's size, the viewport or the thread, for 600 lines */
        static long seen, left = 600;
        static unsigned lw, lh, lvw, lvh;
        static DWORD lt;
        static const char *e;
        static volatile long e_read;   /* read once: getenv each bind cost 1 ms a gameplay frame */
        if (!e_read) e = getenv("XB_VP_LOG"), e_read = 1;
        unsigned tw = s_target[0] ? s_target[0]->w : 0, th = s_target[0] ? s_target[0]->h : 0;
        if (e && seen++ >= atol(e) && left > 0 && (tw != lw || th != lh || (unsigned)vp.Width != lvw || (unsigned)vp.Height != lvh || GetCurrentThreadId() != lt)) {
            left--;
            lw = tw, lh = th, lvw = (unsigned)vp.Width, lvh = (unsigned)vp.Height, lt = GetCurrentThreadId();
            port_log("vp bind %ld: host target %ux%u, viewport %ux%u (game %gx%g), thread %lu\n", seen, tw, th, lvw, lvh, (double)s_vp.w, (double)s_vp.h, (unsigned long)lt);
        }
    }
}
