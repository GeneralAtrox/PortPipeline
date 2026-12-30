/* Transforms, viewport and device capabilities, included by xbp_d3d_state.c. */
/* LTCG can inline a matrix store even when the projection uses SetTransform.
 * Recover the table from that setter, as the state-block code does for flags.
 * Only use it on a mapped CDevice with the matching indexed copy. */
static u32 s_xf_guest;

void xbp_restore_transforms(void)
{
    if (s_xf_guest) memcpy(xbp_ram_write(s_xf_guest, sizeof g_xd.xf), g_xd.xf, sizeof g_xd.xf);
}

static void init_transforms(void)
{
    s_xf_guest = 0;
#ifndef XBP_GPU_REPLAY
    extern const u32 xbp_d3d_device_layout[4];
    if (!xbp_d3d_device_layout[0] || g_xd.device != xbp_d3d_device_layout[0]) return;
    for (u32 i = 0; i < xbp_fn_count; i++) {
        const XbpFn *f = &xbp_fn_table[i];
        if (!f->name || strcmp(f->name, "D3DDevice_SetTransform")) continue;
        const u8 *p = xbp_ram(f->addr, 48u);
        /* shl ecx,6 ... lea edi,[ebx+ecx+disp32]; mov ecx,16; mov esi,edx; rep movsd */
        for (u32 k = 0; p && k + 20u <= 48u; k++) {
            if (memcmp(p + k, "\xC1\xE1\x06\x57\x8D\xBC\x19", 7) ||
                memcmp(p + k + 11, "\xB9\x10\0\0\0\x8B\xF2\xF3\xA5", 9)) continue;
            u32 off = rd32(f->addr + k + 7u);
            if (off < 0x100u || off + sizeof g_xd.xf > xbp_d3d_device_layout[2] ||
                !xbp_ram(g_xd.device + off, sizeof g_xd.xf)) return;
            s_xf_guest = g_xd.device + off;
            xbp_restore_transforms();
            return;
        }
    }
#endif
}

static void sync_transforms(void)
{
    if (!s_xf_guest) return;
    const u8 *table = xbp_ram(s_xf_guest, sizeof g_xd.xf);
    if (!memcmp(table, g_xd.xf, sizeof g_xd.xf)) return;
    for (u32 i = 0; i < 10u; i++) {
        if (!memcmp(g_xd.xf[i], table + i * 64u, 64u)) continue;
        memcpy(g_xd.xf[i], table + i * 64u, 64u);
        XBP_MARK(g_xd.xf[i]);
    }
}

static int h_set_transform(XbCpu *c, u32 *r)
{
    const u8 *m = xbp_ram(D3A(1), 64u);
    if (D3A(0) < 10u && m) {
        memcpy(g_xd.xf[D3A(0)], m, 64u);
        if (s_xf_guest) memcpy(xbp_ram_write(s_xf_guest + D3A(0) * 64u, 64u), g_xd.xf[D3A(0)], 64u);
        XBP_MARK(g_xd.xf[D3A(0)]);
    }
    *r = 0;
    return 1;
}

static int h_get_transform(XbCpu *c, u32 *r)
{
    sync_transforms();
    u8 *m = xbp_ram(D3A(1), 64u);
    if (D3A(0) < 10u && m) xbp_dirty(m, 64), memcpy(m, g_xd.xf[D3A(0)], 64u);
    *r = 0;
    return 1;
}

static void set_line_width(u32 bits)
{
    f32x width;
    memcpy(&width, &bits, sizeof width);
    xbp_d3d_simple_state(0x380u, !(width > 0) ? 0 : width >= 63.875f ? 511u : (u32)(width * 8 + 0.5f));
}

/* The XDK emits slope and constant polygon offsets and enables them
 * together. Positive D3DRS_ZBIAS pulls a decal towards the camera. */
static void set_z_bias(u32 value)
{
    f32x units = -(f32x)value, slope = units * 0.25f;
    u32 bits;
    memcpy(&bits, &slope, sizeof bits);
    xbp_d3d_simple_state(0x384u, bits);
    memcpy(&bits, &units, sizeof bits);
    xbp_d3d_simple_state(0x388u, bits);
    for (u32 m = 0x330u; m <= 0x338u; m += 4u) xbp_d3d_simple_state(m, value != 0);
}

/* D3DVIEWPORT8: X Y Width Height (DWORD) MinZ MaxZ (float) */
static int h_viewport(XbCpu *c, u32 *r)
{
    u32 p = D3A(0);
    for (u32 k = 0; k < 4u; k++) g_xd.vp[k] = (f32x)rd32(p + 4u * k);
    for (u32 k = 4; k < 6u; k++) {
        u32 b = rd32(p + 4u * k);
        memcpy(&g_xd.vp[k], &b, 4);
    }
    XBP_MARK(g_xd.vp);
    *r = 0;
    return 1;
}

/* SetRenderTarget gives the new target a viewport of its whole size and depth range. A game that drew one split-screen
 * view per viewport into an offscreen target then composites it on the back buffer relies on that: a stale viewport
 * squeezes the composite into the last view's rectangle. */
static void viewport_whole_target(void)
{
    u32 w, h;
    xbp_target_size(&w, &h);
    g_xd.vp[0] = g_xd.vp[1] = g_xd.vp[4] = 0, g_xd.vp[2] = (f32x)w, g_xd.vp[3] = (f32x)h, g_xd.vp[5] = 1.0f;
    XBP_MARK(g_xd.vp);
}

/* D3DDevice_SetScissors(Count, Exclusive, pRects): xbp_d3d_scissor.c applies them at each draw */
static int h_set_scissors(XbCpu *c, u32 *r)
{
    u32 n = D3A(0) < 8u ? D3A(0) : 8u;
    const u8 *rects = n && D3A(2) ? xbp_ram(D3A(2), n * 16u) : NULL;
    g_xd.scissor_count = rects ? n : 0;
    g_xd.scissor_exclusive = D3A(1) != 0;
    if (rects) memcpy(g_xd.scissor_rects, rects, n * 16u);
    XBP_MARK(g_xd.scissor_count);
    XBP_MARK(g_xd.scissor_exclusive);
    XBP_MARK(g_xd.scissor_rects);
    return *r = 0, 1;
}

static int h_get_viewport(XbCpu *c, u32 *r)
{
    u32 p = D3A(0);
    u8 *out = xbp_ram(p, 24u);
    if (!p || !out) return *r = 0x8876086Cu, 1;
    for (u32 k = 0; k < 4u; k++) wr32(p + 4u * k, (u32)g_xd.vp[k]);
    xbp_dirty(out, 24u); memcpy(out + 16u, g_xd.vp + 4u, 8u);
    return *r = 0, 1;
}

/* D3DDevice_GetViewportOffsetAndScale(pOffset, pScale): D3DVECTOR4s, depth in the 24-bit buffer's units */
static int h_vp_offset_scale(XbCpu *c, u32 *r)
{
    f32x o[4] = {g_xd.vp[0] + g_xd.vp[2] * 0.5f, g_xd.vp[1] + g_xd.vp[3] * 0.5f, g_xd.vp[4] * 16777215.0f, 0};
    f32x s[4] = {g_xd.vp[2] * 0.5f, -g_xd.vp[3] * 0.5f, (g_xd.vp[5] - g_xd.vp[4]) * 16777215.0f, 1.0f};
    u8 *po = xbp_ram(D3A(0), 16u), *ps = xbp_ram(D3A(1), 16u);
    if (po) xbp_dirty(po, 16), memcpy(po, o, 16u);
    if (ps) xbp_dirty(ps, 16), memcpy(ps, s, 16u);
    *r = 0;
    return 1;
}

/* D3DDevice_GetDeviceCaps(pCaps): the D3DCAPS8 the console's D3D8 copies out of its own table (XDK 4531), with the
 * guard band its device setup writes in. Titles size things from it: D3DX rounds a texture up to powers of two (POW2)
 * and, were SQUAREONLY (0x20) reported, would also square it, cutting a 640x480 movie texture to 512x512. */
static const u32 k_caps[0x35] = {
    1, 0, 0x20000, 0, 0, 0x80000003u, 0, 0x7BBEF0, 0xCF2, 0x377101, 0xFF, 0x1FFF, 0x1FFF, 0xFF, 0x84208, 0x7EC87,
    0x1F030700, 0x1F030700, 0, 0x17, 0, 0x1F, 4096, 4096, 0, 0x2000, 0, 2, 0x501502F9u /* 1e10 */,
    0xCCBEBC20u, 0xCCBEBC20u, 0x4CBEBC20u, 0x4CBEBC20u /* guard band -1e8 -1e8 1e8 1e8 */, 0, 0xFF, 0x80004, 0xFFFFFF,
    4, 4, 0xBB, 8, 0, 4, 0, 0x42800000u /* 64.0 */, 0xFFFF, 0xFFFF, 16, 255, 0xFFFF0101u, 96, 0xFFFF0101u,
    0x3F800000u /* 1.0 */
};

static int h_caps(XbCpu *c, u32 *r)
{
    u32 p = D3A(0);
    for (u32 k = 0; k < 0x35u; k++) wr32(p + 4u * k, k_caps[k]);
    *r = 0;
    return 1;
}
