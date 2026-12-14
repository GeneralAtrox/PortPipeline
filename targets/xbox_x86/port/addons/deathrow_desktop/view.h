/* Presentation only. Both original views must still run (including their
 * occlusion queries). Sample the local playfield at its original aspect,
 * plus both shared indicators and the local health and compass strips. */
static ID3D11PixelShader *dr_views[2];
static int dr_view_failed;

static void dr_blit(void)
{
    int seat = xbp_net_seat();
    if ((unsigned)seat > 1 || dr_view_failed) return;
    u32 state = dr_match_state();
    if ((state != 7 && state != 8) || rd32(DR_MODE) != 3 ||
        rd32(0x5653a4) - 1u > 1 || rd32(0x5653a8) - 1u > 1 ||
        rd32(0x5653ac) != 3 || rd32(0x5653b0) != 3) return;
    if (!dr_views[seat]) {
        static const char source[] =
            "Texture2D t:register(t0); SamplerState s:register(s0);\n"
            "float4 vs_main(uint id:SV_VertexID):SV_Position{return 0;}\n"
            "float4 ps_main(float4 pos:SV_Position,float2 uv:TEXCOORD0):SV_Target {\n"
            " float2 size=float2(640,480), p=uv*size;\n"
            " float left=%d;\n"
            " float2 src=float2(left+uv.x*269,131+uv.y*202);\n"
            " if(p.y<62 && p.x<120) src=float2(55,47)+p;\n"
            " if(p.y<62 && p.x>=544) src=float2(489,47)+p-float2(544,0);\n"
            " if(p.y>=436 && p.x<181) src=float2(left,400)+(p-float2(0,436));\n"
            " if(p.y>=405 && p.x>=585) src=float2(left+214,369)+(p-float2(585,405));\n"
            " return float4(t.SampleLevel(s,src/size,0).rgb,1); }\n";
        ID3D11VertexShader *vs = NULL;
        char code[1536];
        sprintf_s(code, sizeof code, source, seat ? 321 : 51);
        if (!gfx_shaders(code, "deathrow_local_view", &vs, &dr_views[seat])) dr_view_failed = 1;
        if (vs) ID3D11VertexShader_Release(vs);
        if (!dr_views[seat]) return;
        port_log("deathrow: fullscreen local view seat=%d\n", seat);
    }
    ID3D11DeviceContext_PSSetShader(g_gfx.ctx, dr_views[seat], NULL, 0);
}

static void dr_view_stop(void)
{
    xbp_local.blit = NULL;
    for (int i = 0; i < 2; ++i) {
        if (dr_views[i]) ID3D11PixelShader_Release(dr_views[i]);
        dr_views[i] = NULL;
    }
    dr_view_failed = 0;
}

static int dr_view_start(void)
{
    if (strcmp(xbp_disc_digest, MODULE_XBE) || xbp_local.blit) return 0;
    xbp_local.blit = dr_blit;
    return 1;
}
