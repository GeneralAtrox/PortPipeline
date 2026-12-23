/* Draw-id companions for the 360 renderer, after draw_bind and before the real
 * draw. The standalone GPU replay tool links neither the base UI nor guest D3D. */
#ifdef XB_GPU_REPLAY
#define xb_scrub_draw(prim, n, psd, ib, sf) ((void)0)
#define xb_scrub_present(vp) ((void)0)
#else

enum { PICK_INSPECTED = 1, PICK_KILL = 2, PICK_MRT = 4, PICK_DEPTH = 8, PICK_FAILED = 16 };
static u8 *s_ps_flags;
static ID3D11PixelShader **s_ps_pick;
static ID3D11PixelShader *s_pick_generic;
static int s_pick_generic_failed, s_scrub_fresh = 1;
static unsigned s_pick_compiled;

/* The original PS still owns all texture reads, kill and alpha tests. Only
 * shaders exporting depth must run without early depth/stencil testing. */
static ID3D11PixelShader *xb_pick_compile(const XbShader *psd, unsigned flags)
{
    const char *pre = scrub_pick_prelude();
    const char *body = psd ? psd->hlsl : "cbuffer Kit : register(b2) { float4 xb_vte; };\n";
    const char *entry;
    if (!psd)
        entry = "[earlydepthstencil] void ps_pick(float4 pos : SV_Position) { xb_pick_write(pos, 1.0); }\n";
    else if (flags & PICK_DEPTH)
        entry = "float ps_pick(PSIn p) : SV_Depth { PSOut r = xb_orig_main(p);"
                " xb_pick_write(float4(p.xb_pos.xy, r.d, 1.0), r.c.a); return r.d; }\n";
    else if (flags & PICK_MRT)
        entry = "[earlydepthstencil] void ps_pick(PSIn p) { PSOut r = xb_orig_main(p); xb_pick_write(p.xb_pos, r.c.a); }\n";
    else
        entry = "[earlydepthstencil] void ps_pick(PSIn p) { float4 c = xb_orig_main(p); xb_pick_write(p.xb_pos, c.a); }\n";

    /* Keep depth in the original viewport. For a stage resolved down to
     * display size, choose just one source sample per canvas pixel so the
     * same layer doesn't fill several slots. Never enlarge split screens. */
    static const char source[] =
        "%s\n#define main xb_orig_main\n%s\n#undef main\n"
        "void xb_pick_write(float4 pos, float a) {\n"
        "    float2 scale = min(1.0, 0.5 * float2(%u, %u) * xb_vte.xy);\n"
        "    float2 dst = floor(pos.xy * scale);\n"
        "    if (any(floor((dst + 0.5) / scale) != floor(pos.xy))) return;\n"
        "    scrub_pick_write(float4(dst, pos.zw), a);\n"
        "}\n%s";
    size_t bytes = strlen(pre) + strlen(body) + strlen(entry) + sizeof source + 20;
    char *src = malloc(bytes);
    if (!src) return NULL;
    int len = snprintf(src, bytes, source, pre, body, s_game_w, s_game_h, entry);
    ID3DBlob *code = NULL, *err = NULL;
    ID3D11PixelShader *ps = NULL;
    HRESULT hr = len < 0 || (size_t)len >= bytes ? E_FAIL :
        D3DCompile(src, (size_t)len, "xb_scrub", NULL, NULL, "ps_pick", "ps_5_0", 0, 0, &code, &err);
    free(src);
    if (SUCCEEDED(hr))
        hr = ID3D11Device_CreatePixelShader(s_dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), NULL, &ps);
    if (FAILED(hr))
        port_log("scrub: PICK_PASS %08x failed %08lx %s\n", psd ? psd->addr : 0, (unsigned long)hr,
                 err ? (const char *)ID3D10Blob_GetBufferPointer(err) : "");
    else if (psd) s_pick_compiled++;
    if (err) ID3D10Blob_Release(err);
    if (code) ID3D10Blob_Release(code);
    return ps;
}

static ID3D11PixelShader *xb_pick_shader(const XbShader *psd, int need_alpha)
{
    /* shader_for already checked the table index. Keep variants across F6
     * presses, without enlarging the renderer's precreated HostShader rows. */
    size_t row = (size_t)(psd - xb_shader_table);
    if (!s_ps_flags) s_ps_flags = calloc(xb_shader_count, sizeof *s_ps_flags);
    if (!s_ps_flags) return NULL;
    u8 *flags = &s_ps_flags[row];
    if (!*flags) {
        *flags = PICK_INSPECTED;
        if (strstr(psd->hlsl, "xb_gam.z")) *flags |= PICK_KILL;
        if (strstr(psd->hlsl, "struct PSOut")) *flags |= PICK_MRT;
        if (strstr(psd->hlsl, "SV_Depth")) *flags |= PICK_DEPTH;
    }
    if (!need_alpha && !(*flags & PICK_DEPTH) && !((*flags & PICK_KILL) && shader_kill_on())) {
        if (!s_pick_generic && !s_pick_generic_failed) {
            s_pick_generic = xb_pick_compile(NULL, 0);
            s_pick_generic_failed = !s_pick_generic;
        }
        return s_pick_generic;
    }
    if (*flags & PICK_FAILED) return NULL;
    if (!s_ps_pick) s_ps_pick = calloc(xb_shader_count, sizeof *s_ps_pick);
    if (!s_ps_pick) return NULL;
    if (!s_ps_pick[row]) {
        s_ps_pick[row] = xb_pick_compile(psd, *flags);
        if (!s_ps_pick[row]) *flags |= PICK_FAILED;
    }
    return s_ps_pick[row];
}

/* A tiled surface can be taller than the display. Conversely a reduction
 * pass can occupy only a corner of a full-sized surface. Allow two players. */
static int xb_pick_target(void)
{
    if (!s_target[0] || !s_target[0]->rtv || s_target[0]->w < s_tgt_w || s_target[0]->h < s_tgt_h) return 0;
    /* A square shadow viewport can also meet the vertical split thresholds. */
    if (s_vp.w == s_vp.h && s_vp.w < s_game_w) return 0;
    return (s_vp.w >= 0.90f * s_game_w && s_vp.h >= 0.45f * s_game_h) ||
           (s_vp.h >= 0.90f * s_game_h && s_vp.w >= 0.45f * s_game_w);
}

static int xb_pick_resolve(void)
{
    for (unsigned i = 0; i < 16; i++) {
        const XbHostTex *t = s_tex[i];
        if (t && (t->rtv || t->depth || xb_slot_fetch[i][3] == 2) &&
            t->w >= s_tgt_w / 4 && t->h >= s_tgt_h / 4) return 1;
    }
    return 0;
}

static int xb_detect_near_high(const D3D11_DEPTH_STENCIL_DESC *d)
{
    if (d->DepthEnable && d->DepthFunc != D3D11_COMPARISON_ALWAYS && d->DepthFunc != D3D11_COMPARISON_EQUAL)
        return d->DepthFunc == D3D11_COMPARISON_GREATER || d->DepthFunc == D3D11_COMPARISON_GREATER_EQUAL;
    return s_vp.zmin > s_vp.zmax;
}

static const char *xb_pick_comparison(u32 func)
{
    static const char *const names[] = {"never", "less", "equal", "lequal", "greater", "nequal", "gequal", "always"};
    return names[func & 7];
}

static const char *xb_pick_factor(u32 f)
{
    static const char *const names[] = {
        "0", "1", "?", "?", "sc", "isc", "sa", "isa", "dc", "idc", "da", "ida", "bf", "ibf", "ba", "iba", "sat"
    };
    return f < _countof(names) ? names[f] : "?";
}

static void xb_pick_textures(ScrubDrawInfo *d)
{
    for (unsigned i = 0; i < XB_TEX_SLOTS && d->tex_count < _countof(d->tex); i++) {
        const XbHostTex *t = s_tex[i];
        if (!t) continue;
        ScrubTexInfo *tex = &d->tex[d->tex_count++];
        const u32 *fetch = xb_slot_fetch[i];
        tex->slot = i;
        tex->guest_addr = s_tex_guest[i] ? s_tex_guest[i] : fetch[0] & ~0xfffu;
        tex->w = t->w;
        tex->h = t->h;
        tex->fmt = fetch[0] & 63u;
        const u32 words[] = {tex->guest_addr, xb_slot_fetch_w05[i][0], fetch[0], fetch[1], fetch[2], fetch[3], xb_slot_fetch_w05[i][1]};
        const u8 *bytes = (const u8 *)words;
        tex->hash = 2166136261u;
        for (size_t j = 0; j < sizeof words; j++) tex->hash = (tex->hash ^ bytes[j]) * 16777619u;
    }
    /* No fixed-function fog. With 3-4 textures use the same order as tex[]
     * so all four filters and resolve markers fit even for slots 14-16. */
    size_t used = 0;
    if (!d->tex_count) snprintf(d->fog, sizeof d->fog, "n/a");
    for (unsigned j = 0; j < d->tex_count; j++) {
        unsigned i = d->tex[j].slot;
        int linear = xb_ss(i, 16) || xb_ss(i, 20);
        int resolve = xb_slot_fetch[i][3] == 2;
        if (d->tex_count > 2)
            used += snprintf(d->fog + used, sizeof d->fog - used, "%s%s%s", j ? " " : "", linear ? "lin" : "pt", resolve ? "R" : "");
        else
            used += snprintf(d->fog + used, sizeof d->fog - used, "%ss%u:%s%s", j ? " " : "", i, linear ? "lin" : "pt", resolve ? "(R)" : "");
    }
}

/* The microcode's own hash, as shaders.json names it: the container's address changes between builds of the game. */
static void xb_pick_shaders(ScrubDrawInfo *d, const XbShader *psd)
{
    const XbShader *vsd = xb_shader_find(s_vs_addr);
    d->shader_vs_hash = vsd ? vsd->ucode_hash : s_vs_addr;
    d->shader_ps_hash = psd->ucode_hash;
    snprintf(d->vs_desc, sizeof d->vs_desc, "%s 0x%08x", vsd ? "container" : "unknown container", s_vs_addr);
    snprintf(d->ps_desc, sizeof d->ps_desc, "container 0x%08x", s_ps_addr);
}

/* How the wide view treats the draw, the target it goes to and its stencil test. */
static void xb_pick_place(ScrubDrawInfo *d, const D3D11_DEPTH_STENCIL_DESC *ds)
{
    if (s_scene_x != 1) snprintf(d->wide, sizeof d->wide, "hor_plus_3d(%.3f)", (double)s_scene_x);
    else if (s_hud_x != 1 || s_hud_y != 1) snprintf(d->wide, sizeof d->wide, "ui_fitted(%.3f,%.3f)", (double)s_hud_x, (double)s_hud_y);
    else snprintf(d->wide, sizeof d->wide, "1:1");
    snprintf(d->rt_desc, sizeof d->rt_desc, "fmt%d %ux%u", s_target_fmt[0], s_target[0]->w, s_target[0]->h);
    if (ds->StencilEnable)
        snprintf(d->stencil, sizeof d->stencil, "front %s mask %02x write %02x", xb_pick_comparison((u32)ds->FrontFace.StencilFunc - 1),
                 ds->StencilReadMask, ds->StencilWriteMask);
    d->guest_vp[0] = (int)s_vp.x, d->guest_vp[1] = (int)s_vp.y, d->guest_vp[2] = (int)s_vp.w, d->guest_vp[3] = (int)s_vp.h;
    for (unsigned i = 0; i < XB_TEX_SLOTS; i++) d->tex_total += s_tex[i] != NULL;
}

static void xb_pick_raster(ScrubDrawInfo *d)
{
    D3D11_RASTERIZER_DESC rs = {0};
    if (s_sf.rs) ID3D11RasterizerState_GetDesc(s_sf.rs, &rs);
    const char *cull = d->prim == 8 ? "none(rect)" : "none";
    if (rs.FillMode == D3D11_FILL_WIREFRAME) cull = "wire";
    else if (rs.CullMode == D3D11_CULL_FRONT || rs.CullMode == D3D11_CULL_BACK)
        cull = (rs.CullMode == D3D11_CULL_FRONT) == !!rs.FrontCounterClockwise ? "ccw" : "cw";
    snprintf(d->cull, sizeof d->cull, "%s", cull);
    if (rs.ScissorEnable) {
        UINT count = 1;
        D3D11_RECT r = {0};
        ID3D11DeviceContext_RSGetScissorRects(s_ctx, &count, &r);
        d->scissor[0] = r.left;
        d->scissor[1] = r.top;
        d->scissor[2] = r.right - r.left;
        d->scissor[3] = r.bottom - r.top;
    }
    d->viewport[0] = (int)(s_sf.vp.TopLeftX + 0.5f);
    d->viewport[1] = (int)(s_sf.vp.TopLeftY + 0.5f);
    d->viewport[2] = (int)(s_sf.vp.Width + 0.5f);
    d->viewport[3] = (int)(s_sf.vp.Height + 0.5f);
}

/* Read the actual host comparison (including a mirrored depth range).
 * A HUD draw can retain enabled guest depth with no surface bound. */
static int xb_pick_state(ScrubDrawInfo *d, const D3D11_DEPTH_STENCIL_DESC *ds, u32 mask)
{
    int z_on = ds->DepthEnable && ds->DepthFunc != D3D11_COMPARISON_ALWAYS;
    int z_write = z_on && ds->DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL;
    int blend = xb_rs(60) != 0, screen = !xb_rs(304);
    int quad = (d->prim == 8 && d->vtx_count == 3) || (screen && d->vtx_count <= 6);
    u32 src = xb_rs(72), dst = xb_rs(76), op = xb_rs(80);
    int dark = op == 0 && ((!src && (dst == 4 || dst == 5)) || (src == 8 && !dst));
    if (!z_write && (xb_pick_resolve() || (!z_on && quad))) d->pass_type = SCRUB_POST;
    else if (!z_write && blend && dark) d->pass_type = SCRUB_SHADOW;
    else if (!z_on || screen) d->pass_type = SCRUB_HUD;
    else if (blend || !z_write) d->pass_type = SCRUB_ALPHA;
    else d->pass_type = SCRUB_OPAQUE;
    d->alpha_cut = blend && op <= 1 && (src == 6 || src == 16) && (dst == 7 || dst == 1);
    if (blend)
        snprintf(d->blend, sizeof d->blend, "%s/%s op%u a:%u/%u m=0x%x", xb_pick_factor(src), xb_pick_factor(dst), op,
                 xb_rs(64) ? xb_rs(84) : src, xb_rs(64) ? xb_rs(88) : dst, mask);
    else
        snprintf(d->blend, sizeof d->blend, "off mask=0x%x rt0=fmt%d^%d", mask, s_target_fmt[0], s_target_bias[0]);
    if (!z_on) snprintf(d->depth, sizeof d->depth, "%s", xb_depth_on() && s_sf.dsv ? "off" : "off (no dsv)");
    else snprintf(d->depth, sizeof d->depth, "%s %s%s%s", xb_pick_comparison((u32)ds->DepthFunc - 1), z_write ? "write" : "ro",
                  ds->StencilEnable ? " st" : "", zflip_vs_on() ? " zflip" : "");

    /* Match kit_regs: alpha-to-mask only replaces an inactive alpha test. */
    u32 func = dev_words_on() ? ((s_dw[1] & 8u) ? s_dw[1] & 7u : 7u) : xb_rs(96) ? xb_rs(104) : 7u;
    int a2m = func >= 7 && (dev_words_on() ? (s_dw[1] & 16u) != 0 : xb_rs(336) != 0);
    if (func < 7) snprintf(d->alpha_test, sizeof d->alpha_test, "%s %u", xb_pick_comparison(func), xb_rs(100));
    else snprintf(d->alpha_test, sizeof d->alpha_test, "%s", a2m ? "gt 127 (a2m)" : "off");
    return func < 7 || a2m || d->alpha_cut;
}

static void xb_scrub_record(unsigned prim, unsigned n, const XbShader *psd, GeometrySpan ib, int sf)
{
    if (!s_scrub_fresh && !g_scrub_pick_active) return;
    if (!psd || !s_ps_addr || !psd->hlsl || s_flat_ps || !xb_pick_target()) return;
    u32 mask = (dev_words_on() ? s_dw[0] : xb_rs(212)) & 15u;
    if (!mask) return;
    D3D11_DEPTH_STENCIL_DESC ds = {0};
    if (xb_depth_on() && depth_tex() && s_sf.ds && s_sf.ds != s_depth_off)
        ID3D11DepthStencilState_GetDesc(s_sf.ds, &ds);
    if (!g_scrub_pick_active) {
        s_scrub_fresh = 0;
        g_scrub_near_high = xb_detect_near_high(&ds);
        scrub_pick_begin_frame(s_tgt_w, s_tgt_h);
        if (!g_scrub_pick_active) return;
    }

    ScrubDrawInfo info = {0};
    info.prim = prim;
    info.vtx_count = n;
    info.tri_count = prim == 4 ? n / 3 : prim == 6 && n > 2 ? n - 2 : prim == 8 ? n / 3 * 2 : prim >= 17 ? n : 0;
    xb_pick_shaders(&info, psd);
    xb_pick_place(&info, &ds);
    int need_alpha = xb_pick_state(&info, &ds, mask);
    ID3D11PixelShader *ps = xb_pick_shader(psd, need_alpha);
    if (!ps) return;
    xb_pick_raster(&info);
    xb_pick_textures(&info);
    info.caller_n = xb_d3d_draw_callers(info.caller_stack);
    info.guest_pc = info.caller_stack[0];
    u32 id = scrub_pick_add_draw(&info);
    if (!scrub_pick_begin_draw(id, ps)) return;
    /* Reuse IASetIndexBuffer and the filter's IB offset update. Suppress
     * sf_check only on the companion; the real draw checks restored state. */
    draw_issue(sf, 1, ib, n);
    scrub_pick_end_draw();
}

static inline void xb_scrub_draw(unsigned prim, unsigned n, const XbShader *psd, GeometrySpan ib, int sf)
{
    if (!g_scrub_pick_active && !g_scrub_arm_next) {
        s_scrub_fresh = 0;
        return;
    }
    xb_scrub_record(prim, n, psd, ib, sf);
}

static void xb_scrub_present(const D3D11_VIEWPORT *vp)
{
    /* An arm arriving after an unrecorded draw belongs to the next frame.
     * A frame armed from the start but with no eligible draws is empty. */
    if (!g_scrub_pick_active) {
        if (s_scrub_fresh) scrub_pick_begin_frame(s_tgt_w, s_tgt_h);
        else scrub_pick_begin_frame(0, 0);
    }
    if (g_scrub_pick_active) {
        scrub_pick_set_view_rect((u32)(vp->TopLeftX + 0.5f), (u32)(vp->TopLeftY + 0.5f),
                                 (u32)(vp->Width + 0.5f), (u32)(vp->Height + 0.5f));
        scrub_pick_end_frame();
        port_log("scrub: %u new PICK_PASS variants, near_high=%d\n", s_pick_compiled, g_scrub_near_high);
        s_pick_compiled = 0;
#ifdef XB_D3D_STATES_3529
        window_scrub_ready_3529();
#endif
    }
    s_scrub_fresh = 1;
}
#endif
