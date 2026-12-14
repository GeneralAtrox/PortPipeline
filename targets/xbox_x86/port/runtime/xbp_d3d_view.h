/* Transforms, viewport and device capabilities, included by xbp_d3d_state.c. */
static int h_set_transform(XbCpu *c, u32 *r)
{
    const u8 *m = xbp_ram(D3A(1), 64u);
    if (D3A(0) < 10u && m) {
        memcpy(g_xd.xf[D3A(0)], m, 64u);
        XBP_MARK(g_xd.xf[D3A(0)]);
    }
    *r = 0;
    return 1;
}

static int h_get_transform(XbCpu *c, u32 *r)
{
    u8 *m = xbp_ram(D3A(1), 64u);
    if (D3A(0) < 10u && m) memcpy(m, g_xd.xf[D3A(0)], 64u);
    *r = 0;
    return 1;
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

static int h_get_viewport(XbCpu *c, u32 *r)
{
    u32 p = D3A(0);
    u8 *out = xbp_ram(p, 24u);
    if (!p || !out) return *r = 0x8876086Cu, 1;
    for (u32 k = 0; k < 4u; k++) wr32(p + 4u * k, (u32)g_xd.vp[k]);
    memcpy(out + 16u, g_xd.vp + 4u, 8u);
    return *r = 0, 1;
}

/* D3DDevice_GetViewportOffsetAndScale(pOffset, pScale): D3DVECTOR4s, depth in the 24-bit buffer's units */
static int h_vp_offset_scale(XbCpu *c, u32 *r)
{
    f32x o[4] = {g_xd.vp[0] + g_xd.vp[2] * 0.5f, g_xd.vp[1] + g_xd.vp[3] * 0.5f, g_xd.vp[4] * 16777215.0f, 0};
    f32x s[4] = {g_xd.vp[2] * 0.5f, -g_xd.vp[3] * 0.5f, (g_xd.vp[5] - g_xd.vp[4]) * 16777215.0f, 1.0f};
    u8 *po = xbp_ram(D3A(0), 16u), *ps = xbp_ram(D3A(1), 16u);
    if (po) memcpy(po, o, 16u);
    if (ps) memcpy(ps, s, 16u);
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
