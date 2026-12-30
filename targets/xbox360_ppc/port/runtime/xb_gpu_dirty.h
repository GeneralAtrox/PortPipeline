/* Inputs consumed by draw_bind. A context reset forces a full bind, and the
 * comparison draw always recomputes everything independently. */
extern u32 xb_rs_epoch;
extern volatile long xb_ss_dirty;
static ID3D11SamplerState *s_slot_sampler[XB_TEX_SLOTS];
static u32 s_ps_sampler_due, s_ps_volume;
static int s_ps_extra, s_output_valid;

static int bind_fast(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_BIND_DIRTY"); on = !(e && *e == '0'); }
    return on;
}

static ID3D11SamplerState *slot_sampler(unsigned i, int fast)
{
    if (!fast || (s_dirty_sampler & (1u << i))) {
        s_slot_sampler[i] = s_tex[i] ? sampler_for_draw(i) : s_sampler;
        if (s_slot_sampler[i] || !s_tex[i]) s_dirty_sampler &= ~(1u << i);
    }
    return s_slot_sampler[i];
}

static ID3D11ShaderResourceView *slot_view(unsigned i, u32 volume, int extra)
{
    XbHostTex *t = s_tex[i];
    if (i == XB_VS_TEX_STAGE && !extra) return NULL;
    if (t && t->stack && (volume & (1u << i)) && (xb_slot_fetch[i][0] & 0x400u) &&
        t->stack->vd == 1u + (xb_slot_fetch[i][1] >> 26)) t = t->stack;
    return t ? t->srv : NULL;
}

static void bind_pixel_slots(int sf, int fast, HostShader *ps, int extra)
{
    unsigned long i;
    u32 volume = ps ? ps->volume_slots & 0xffffu : 0;
    u32 sm = fast ? s_ps_sampler_due & 0xffffu : 0xffffu;
    u32 srv = fast ? s_dirty_tex | (s_ps_volume ^ volume) | ((u32)(extra != s_ps_extra) << 16) : 0x1ffffu;
    int change = !sf;
    while (_BitScanForward(&i, sm)) {
        ID3D11SamplerState *v = slot_sampler(i, fast);
        if (s_sf.sm[i] != v) s_sf.sm[i] = v, change = 1;
        sm &= sm - 1u;
    }
    if (change) ID3D11DeviceContext_PSSetSamplers(s_ctx, 0, 16, s_sf.sm);
    change = !sf;
    while (_BitScanForward(&i, srv)) {
        ID3D11ShaderResourceView *v = slot_view(i, volume, extra);
        if (s_sf.srv[i] != v) s_sf.srv[i] = v, change = 1;
        srv &= srv - 1u;
    }
    if (change) ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, XB_TEX_SLOTS, s_sf.srv);
    s_ps_volume = volume;
    s_ps_extra = extra;
    s_dirty_tex = s_ps_sampler_due = 0;
}

/* Device words are thread local, and may differ even with no render state setter.
 * A scissor draw still needs raster_for_draw's RSSetScissorRects side effect. */
static int output_changed(int fast, unsigned prim, int colour)
{
    static u32 last[12];
    u32 key[] = {xb_rs_epoch, s_dc, s_dw[0], s_dw[2], (u32)dev_words_on(), (u32)depth_word_on(),
                 (u32)xb_depth_on(), s_vp.zmin > s_vp.zmax, prim == 8, (u32)colour, s_flat_ps != NULL, s_hud_x != 1 || s_hud_y != 1};
    if (!fast || !s_output_valid || memcmp(key, last, sizeof key)) {
        memcpy(last, key, sizeof key);
        s_output_valid = 1;
        return 1;
    }
    return (s_scissor_set && xb_rs(200)) || s_hud_x != 1 || s_hud_y != 1;
}

static void kit_extra(u32 *kb, int gamma, int extra, int fast)
{
    kb[11] = gamma ? xb_tex_gamma[XB_VS_TEX_STAGE] & 15u : 0;
    if (extra && s_tex[XB_VS_TEX_STAGE]) {
        D3D11_SAMPLER_DESC sampler;
        ID3D11SamplerState_GetDesc(slot_sampler(XB_VS_TEX_STAGE, fast), &sampler);
        kb[20] = sampler.AddressU;
        kb[21] = sampler.AddressV;
        kb[22] = sampler.Filter == D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        kb[23] = sampler.BorderColor[0] != 0.0f;
    }
}

/* The packed texture fields are updated at the slots that changed. A clean
 * draw reuses b2 even when the ring needs a new copy after a wrap. */
static const u32 *kit_cached(int fast, int gamma, int extra, int *changed)
{
    static u32 kb[64], last[12];
    static float w, h;
    u32 key[] = {xb_rs_epoch, s_dw[1], (u32)dev_words_on(), (u32)zflip_vs_on(),
                 (u32)s_target_bias[0], (u32)s_target_fmt[0], (u32)gamma, (u32)extra, s_game_w, s_game_h,
                 gamma ? xb_tex_gamma[XB_VS_TEX_STAGE] & 15u : 0, s_tex[XB_VS_TEX_STAGE] != NULL};
    unsigned long i;
    *changed = !fast || s_dirty_kit || w != s_vp.w || h != s_vp.h ||
               (extra && s_tex[XB_VS_TEX_STAGE] && (s_dirty_sampler & (1u << XB_VS_TEX_STAGE))) ||
               memcmp(last, key, sizeof key) || memcmp(kb + 12, s_bool_const, sizeof s_bool_const);
    if (*changed) {
        memcpy(last, key, sizeof key);
        w = s_vp.w, h = s_vp.h;
        if (!fast) kit_regs(kb);
        else {
            kit_scalars(kb);
            memcpy(kb + 12, s_bool_const, sizeof s_bool_const);
            memset(kb + 20, 0, 4 * sizeof *kb);
            while (_BitScanForward(&i, s_dirty_kit)) {
                unsigned shift = (i & 7u) * 4u, j = i >> 3;
                u32 mask = ~(15u << shift);
                if (i < 16) kb[8 + j] = (kb[8 + j] & mask) | ((s_channels[i] & 15u) << shift);
                kb[24 + j] = (kb[24 + j] & mask) | ((s_channels[i] >> 4) << shift);
                s_dirty_kit &= s_dirty_kit - 1u;
            }
        }
        kit_extra(kb, gamma, extra, fast);
        s_dirty_kit = 0;
    }
    if (s_target[0] && ((float *)kb)[7] != 2.0f) s_target[0]->alpha2 = ((float *)kb)[7] == 4.0f;
    return kb;
}
