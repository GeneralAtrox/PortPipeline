/* NV097 depth and stencil state. The reference is dynamic, so changing
 * the threshold of a masked draw does not require another state object. */
static D3D11_STENCIL_OP stencil_op(u32 op)
{
    switch (op) {
    case 0: return D3D11_STENCIL_OP_ZERO;
    case 0x1E01: return D3D11_STENCIL_OP_REPLACE;
    case 0x1E02: return D3D11_STENCIL_OP_INCR_SAT;
    case 0x1E03: return D3D11_STENCIL_OP_DECR_SAT;
    case 0x150A: return D3D11_STENCIL_OP_INVERT;
    case 0x8507: return D3D11_STENCIL_OP_INCR;
    case 0x8508: return D3D11_STENCIL_OP_DECR;
    default: return D3D11_STENCIL_OP_KEEP;
    }
}

static ID3D11DepthStencilState *depth_state(void)
{
    static u64 keys[NCACHE];
    static u32 replace;
    const u32 *rs = g_xd.simple;
    u32 on = g_xd.zenable != 0, fn = rs[0x15] & 7u, wr = rs[0x17] != 0;
    D3D11_DEPTH_STENCIL_DESC d = {0};
    u64 key = on | fn << 1 | wr << 4;
    if (g_xd.stencil) {
        D3D11_DEPTH_STENCILOP_DESC *face = &d.FrontFace;
        d.StencilEnable = TRUE;
        d.StencilWriteMask = (UINT8)rs[0x18];
        d.StencilReadMask = (UINT8)rs[0x1B];
        face->StencilFunc = (D3D11_COMPARISON_FUNC)((rs[0x19] & 7u) + 1u);
        face->StencilFailOp = stencil_op(rs[0x1C]);
        face->StencilDepthFailOp = stencil_op(rs[0x1D]);
        face->StencilPassOp = stencil_op(rs[0x1E]);
        d.BackFace = *face;
        key |= 32u | (u64)d.StencilWriteMask << 6 | (u64)d.StencilReadMask << 14 |
               (u64)face->StencilFunc << 22 | (u64)face->StencilFailOp << 26 |
               (u64)face->StencilDepthFailOp << 30 | (u64)face->StencilPassOp << 34;
    }
    u32 i;
    for (i = 0; i < NCACHE && s_dss[i]; ++i)
        if (keys[i] == key) return s_dss[i];
    if (i == NCACHE) {
        i = replace++ % NCACHE;
        ID3D11DepthStencilState_Release(s_dss[i]);
        s_dss[i] = NULL;
    }
    keys[i] = key;
    d.DepthEnable = on || wr;
    d.DepthWriteMask = wr ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    d.DepthFunc = on ? (D3D11_COMPARISON_FUNC)(fn + 1u) : D3D11_COMPARISON_ALWAYS;
    ID3D11Device_CreateDepthStencilState(g_gfx.dev, &d, &s_dss[i]);
    return s_dss[i];
}
