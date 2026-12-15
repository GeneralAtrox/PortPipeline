/* Presentation only. Keep every retail draw and occlusion query. 13C480
 * assigns controller and view independently, so team order and vacant seats
 * cannot be inferred from the pad index. 13C5B0 lays out the viewports. */
static ID3D11PixelShader *dr_views[4];
static int dr_rects[4][4];

static int dr_viewport(u32 seat, int rect[4])
{
    u32 match = rd32(DR_MATCH);
    if (!match || !xbp_ram(match, 0x10e468)) return 0;
    u32 count = rd32(match + 0x10e464);
    if (count < 2 || count > 4) return 0;
    for (u32 i = 0; i < count; ++i) {
        u32 view = rd32(0x26b6c0 + i * 4);
        if (!view || !xbp_ram(view, 0xf4)) continue;
        u32 actor = rd32(view + 0xf0);
        if (!actor || !xbp_ram(actor, 0xe00)) continue;
        u32 human = rd32(actor + 0xdfc);
        if (!human || !xbp_ram(human, 0x50) || human != rd32(actor + 0xdf0) ||
            rd32(human + 0x48) != view || rd32(human + 0x4c) != seat) continue;
        u32 box = 0x2ada10 + 0x4b0 * i;
        float w = dr_float(box), h = dr_float(box + 4);
        float x = dr_float(box + 8), y = dr_float(box + 12);
        if (!(w >= 100 && h >= 100 && x >= 0 && y >= 0 && x + w <= 642 && y + h <= 482)) return 0;
        rect[0] = (int)roundf(x);
        rect[1] = (int)roundf(y);
        rect[2] = (int)roundf(w) - 1;
        rect[3] = (int)roundf(h) - 1;
        return 1;
    }
    return 0;
}

static int dr_view_failed;

static void dr_blit(void)
{
    int seat = xbp_net_seat();
    if (!xbp_net_active() || (unsigned)seat >= 4 || dr_view_failed) return;
    u32 state = dr_match_state();
    int rect[4];
    if ((state != 7 && state != 8) || rd32(DR_MODE) != 3 || !dr_viewport((u32)seat, rect)) return;
    if (dr_views[seat] && memcmp(rect, dr_rects[seat], sizeof rect)) {
        ID3D11PixelShader_Release(dr_views[seat]);
        dr_views[seat] = NULL;
    }
    if (!dr_views[seat]) {
        static const char source[] =
            "Texture2D t:register(t0); SamplerState s:register(s0);\n"
            "float4 vs_main(uint id:SV_VertexID):SV_Position{return 0;}\n"
            "float4 ps_main(float4 pos:SV_Position,float2 uv:TEXCOORD0):SV_Target {\n"
            " float2 size=float2(640,480), p=uv*size;\n"
            " float2 origin=float2(%d,%d), box=float2(%d,%d);\n"
            " float2 crop=size*min(box.x/size.x,box.y/size.y);\n"
            " float2 src=origin+0.5*box+(uv-0.5)*crop;\n"
            " if(box.y>300) {\n"
            "   if(p.y<62 && p.x<120) src=float2(55,47)+p;\n"
            "   if(p.y<62 && p.x>=544) src=float2(489,47)+p-float2(544,0);\n"
            " } else if(p.y>=30 && p.y<158) {\n"
            "   if(p.x<246) src=float2(267,52)+float2(p.x,p.y-30)/2.36;\n"
            "   if(p.x>=446) src=float2(279,252)+float2(p.x-446,p.y-30)/2.36;\n"
            " }\n"
            " if(box.y>300 && p.y>=436 && p.x<181) src=float2(origin.x,400)+(p-float2(0,436));\n"
            " if(box.y>300 && p.y>=405 && p.x>=585) src=float2(origin.x+214,369)+(p-float2(585,405));\n"
            " return float4(t.SampleLevel(s,src/size,0).rgb,1); }\n";
        ID3D11VertexShader *vs = NULL;
        char code[1536];
        memcpy(dr_rects[seat], rect, sizeof rect);
        sprintf_s(code, sizeof code, source, rect[0], rect[1], rect[2], rect[3]);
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
    for (int i = 0; i < 4; ++i) {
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
