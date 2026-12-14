/* Vertex shader diagnostics, private to xbp_d3d_vsh.c. */
static int trace_enabled(void)
{
    static int left = -1;
    char v[16] = {0};
    if (left < 0) left = GetEnvironmentVariableA("XBP_TRACE_DRAWS", v, sizeof v) ? atoi(v) : 0;
    if (left <= 0) return 0;
    left--;
    return 1;
}

static void trace(const XbpVsh *s, u32 prim, u32 n, u32 count)
{
    port_log("vsh draw: shader %08x (%u insns, %s), prim %u, %u vertices, %u drawn, tex0 %08x (fmt %08x)\n", g_xd.vshader, s->n,
             s->std ? "viewport step" : "screen space", prim, n, count, g_xd.tex[0], g_xd.tex[0] ? xbp_texture_format(g_xd.tex[0]) : 0);
    for (u32 i = 0; i < n && i < 4u; i++)
        port_log("  v%u: pos %g %g %g %g colour %08x uv %g %g\n", i, s_out[i].p[0], s_out[i].p[1], s_out[i].p[2], s_out[i].p[3],
                 s_out[i].c, s_out[i].uv[0], s_out[i].uv[1]);
    for (u32 i = 0; i < 4u; i++)
        port_log("  c%u: %g %g %g %g\n", i, g_xbp_vc[i][0], g_xbp_vc[i][1], g_xbp_vc[i][2], g_xbp_vc[i][3]);
    for (u32 i = 0; i < s->n; i++)
        port_log("  insn %u: %08x %08x %08x %08x\n", i, s->code[i][0], s->code[i][1], s->code[i][2], s->code[i][3]);
    for (u32 k = 0; k < 16u; k++)
        if (s->in[k].used) port_log("  v%u from stream %u +%u type %02x\n", k, s->in[k].stream, s->in[k].offset, s->in[k].type);
}
