/* Vertex constant uploads and queries for the D3D8 dispatch table.
 * Nearest existing: xbp_d3d_vsh.c interprets the instructions using this bank. */
static int h_shader_size(XbCpu *c, u32 *r)
{
    const XbpVsh *shader = find(D3A(0));
    u32 out = D3A(1);
    if (!shader) return *r = 0x8876086Cu, 1;
    if (out) wr32(out, shader->n);
    return *r = 0, 1;
}

static void set_consts(s32 reg, u32 src, u32 n)
{
    static u32 told;
    static int tracing = -1;
    if (tracing < 0) tracing = GetEnvironmentVariableA("XBP_TRACE_DRAWS", NULL, 0) != 0;
    if (tracing && told < 40u) {
        u32 w0 = rd32(src), w1 = rd32(src + 4u);
        f32x f0, f1;
        memcpy(&f0, &w0, 4), memcpy(&f1, &w1, 4);
        told++, port_log("vsh constants %d x%u: %g %g ...\n", reg, n, f0, f1);
    }
    if ((u32)reg < 192u && n <= 192u - (u32)reg && n && xbp_low_ram(src, 16u * n)) {
        for (u32 i = 0; i < n; i++) xbp_block_mark_constant((u32)reg + i);
        memcpy(g_xbp_vc[reg], xbp_mem + src, 16u * n);
        return;
    }
    for (u32 i = 0; i < n; i++) {
        s32 at = reg + (s32)i;
        if (at >= 0 && at < 192) {
            xbp_block_mark_constant((u32)at);
            u32 addr = src + 16u * i;
            if (xbp_low_ram(addr, 16)) {
                memcpy(g_xbp_vc[at], xbp_mem + addr, 16);
                continue;
            }
            for (u32 k = 0; k < 4u; k++) {
                u32 w = rd32(src + 16u * i + 4u * k);
                memcpy(&g_xbp_vc[at][k], &w, 4);
            }
        }
    }
}

static int h_c1(XbCpu *c, u32 *r) { set_consts((s32)c->ecx, c->edx, 1); *r = 0; return 1; }
static int h_c4(XbCpu *c, u32 *r) { set_consts((s32)c->ecx, c->edx, 4); *r = 0; return 1; }
static int h_cn_fast(XbCpu *c, u32 *r) { set_consts((s32)c->ecx, c->edx, D3A(0) / 4u); *r = 0; return 1; }
static int h_cn(XbCpu *c, u32 *r) { set_consts((s32)D3A(0) + 96, D3A(1), D3A(2)); *r = 0; return 1; }
static int h_select(XbCpu *c, u32 *r) { if (D3A(0)) g_xd.vshader = D3A(0); *r = 0; return 1; }
static int h_nothing(XbCpu *c, u32 *r) { (void)c; *r = 0; return 1; }

/* D3DDevice_GetVertexShaderConstant(slot, pConstantData, ConstantCount) */
static int h_get(XbCpu *c, u32 *r)
{
    for (u32 i = 0; i < D3A(2); i++) {
        s32 at = (s32)D3A(0) + (s32)i;
        for (u32 k = 0; k < 4u; k++) {
            u32 w = 0;
            if (at >= 0 && at < 192) memcpy(&w, &g_xbp_vc[at][k], 4);
            wr32(D3A(1) + 16u * i + 4u * k, w);
        }
    }
    *r = 0;
    return 1;
}
