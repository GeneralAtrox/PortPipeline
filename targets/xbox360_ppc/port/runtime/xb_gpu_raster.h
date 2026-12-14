/* Guest rasterizer state, shared by streamed and immediate draws in xb_gpu.c. */
#include <limits.h>
static D3D11_RECT s_scissor = {0, 0, 0x7fffffff, 0x7fffffff};
static int s_scissor_set;

void xb_gpu_scissor(int left, int top, int right, int bottom)
{
    s_scissor.left = left, s_scissor.top = top, s_scissor.right = right, s_scissor.bottom = bottom;
    s_scissor_set = 1;
}

static LONG scissor_edge(LONG edge, float low, float high, float scale, float fit)
{
    float x = (float)edge;
    x = x < low ? low : x > high ? high : x;
    if (fit != 1) x = x * fit + (low + high) * 0.5f * (1 - fit);
    return (LONG)ceilf(x * scale);
}

#ifdef XB_RECT_CULL_STATE
static ID3D11RasterizerState *raster_for_draw(unsigned prim)
#else
static ID3D11RasterizerState *raster_for_draw(void)
#endif
{
    static struct {
        unsigned flags, bias, slope;
        ID3D11RasterizerState *state;
    } cache[64];
    static int cw = -1, flip = -1;
    unsigned flags = 0, bias = 0, slope = 0, i;
    int scissor = s_scissor_set && xb_rs(200) != 0;   /* the SDKs' row 50 is the scissor enable */
#ifdef XB_FIT_SPRITE_VS
    /* The half-pixel correction moves the raster viewport, but the fitted
     * image still ends at the original edge. Clip the South Wall border
     * there even when the guest disabled its own scissor. */
    int fit = s_vs_addr == XB_FIT_SPRITE_VS && (s_hud_x != 1 || s_hud_y != 1);
    int guest_clip = scissor;
    scissor |= fit;
#endif
    if (xb_depth_on()) {
        if (cw < 0) { const char *e = getenv("XB_CULL_WORD"); cw = !(e && e[0] == '0'); }   /* on unless "0" (2026-12-09) */
        if (flip < 0) { const char *e = getenv("XB_CULL_FLIP"); flip = e && e[0] == '1'; }
        flags = (cw && dev_words_on() ? s_dw[2] : xb_rs(56)) & 7u;
#ifdef XB_RECT_CULL_STATE
        /* Too Human leaves the scene's mode word (6, back-face culling)
         * on rectangle copies even after setting CULLMODE to none. The
         * host creates two triangles for these and can reject both. Keep
         * the winding bit and honour no-cull only for rectangle lists. */
        if (prim == 8 && !xb_rs(56)) flags &= ~3u;
#endif
        if ((flags & 3u) == 3u) flags = 4u;   /* the fallback raster state culls neither face */
        flags ^= (unsigned)flip << 2;
        bias = xb_rs(208);    /* D3DRS_DEPTHBIAS (0xd0): a fraction of the depth range */
        slope = xb_rs(204);   /* D3DRS_SLOPESCALEDEPTHBIAS (0xcc): a plain factor */
        if (s_vp.zmin > s_vp.zmax && !zflip_vs_on()) bias ^= 0x80000000u, slope ^= 0x80000000u;
    } else if (!scissor) {
        return s_raster;
    }
    if (scissor) {
        D3D11_RECT r;
        r.left = scissor_edge(s_scissor.left, s_vp.x, s_vp.x + s_vp.w, viewport_scale_x(), s_hud_x);
        r.top = scissor_edge(s_scissor.top, s_vp.y, s_vp.y + s_vp.h, s_scale_y, s_hud_y);
        r.right = scissor_edge(s_scissor.right, s_vp.x, s_vp.x + s_vp.w, viewport_scale_x(), s_hud_x);
        r.bottom = scissor_edge(s_scissor.bottom, s_vp.y, s_vp.y + s_vp.h, s_scale_y, s_hud_y);
#ifdef XB_FIT_SPRITE_VS
        if (fit) {
            LONG x = (LONG)roundf(s_vp.w * viewport_scale_x() * (1 - s_hud_x) * 0.5f);
            LONG y = (LONG)roundf(s_vp.h * s_scale_y * (1 - s_hud_y) * 0.5f);
            LONG right = (LONG)roundf(s_vp.w * viewport_scale_x()) - x;
            LONG bottom = (LONG)roundf(s_vp.h * s_scale_y) - y;
            if (!guest_clip || r.left < x) r.left = x;
            if (!guest_clip || r.top < y) r.top = y;
            if (!guest_clip || r.right > right) r.right = right;
            if (!guest_clip || r.bottom > bottom) r.bottom = bottom;
        }
#endif
        if (r.right < r.left) r.right = r.left;
        if (r.bottom < r.top) r.bottom = r.top;
        ID3D11DeviceContext_RSSetScissorRects(s_ctx, 1, &r);
        flags |= 8u;
    }
    for (i = 0; i < sizeof cache / sizeof cache[0] && cache[i].state; i++)
        if (cache[i].flags == flags && cache[i].bias == bias && cache[i].slope == slope) return cache[i].state;
    {
        D3D11_RASTERIZER_DESC rs = {0};
        ID3D11RasterizerState *state = 0;
        float offset;
        memcpy(&offset, &bias, sizeof offset);
        memcpy(&rs.SlopeScaledDepthBias, &slope, sizeof rs.SlopeScaledDepthBias);
        /* These are the D3D9 render states, not the GPU's offset words: D24_UNORM takes the
           constant in 2^-24 units and the slope factor as it is. Round away from zero to keep
           sub-unit offsets. */
        double units = (double)offset * 16777216.0;
        rs.DepthBias = units >= INT_MAX ? INT_MAX : units <= INT_MIN ? INT_MIN :
                       units > 0 ? (INT)ceil(units) : units < 0 ? (INT)floor(units) : 0;
        rs.FillMode = D3D11_FILL_SOLID;
        rs.CullMode = (flags & 1u) ? D3D11_CULL_FRONT : (flags & 2u) ? D3D11_CULL_BACK : D3D11_CULL_NONE;
        rs.FrontCounterClockwise = (flags & 4u) == 0;
        rs.DepthClipEnable = TRUE;
        rs.ScissorEnable = scissor;
        if (FAILED(ID3D11Device_CreateRasterizerState(s_dev, &rs, &state))) return s_raster;
        if (i == sizeof cache / sizeof cache[0]) {
            static unsigned next;
            i = next++ % (sizeof cache / sizeof cache[0]);
            ID3D11RasterizerState_Release(cache[i].state);
        }
        cache[i].flags = flags, cache[i].bias = bias, cache[i].slope = slope, cache[i].state = state;
        return state;
    }
}
