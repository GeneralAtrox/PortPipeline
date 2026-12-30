/* The draw's constant buffer (DrawConstants): the texture factor, fog, alpha test, texture-stage words and the pixel
 * shader's program, written only when they change. Included by xbp_d3d_gpu.c. */
static int update_constants(const u32 *program, u32 kind, u32 textures, XbpTexInfo tex[4], const D3D11_VIEWPORT *vp, float width)
{
    D3D11_MAPPED_SUBRESOURCE m;
    u32 tf = g_xd.tfactor, fog = g_xd.fog.color;
    DrawConstants vals = {
        {kind, (g_xd.simple[0] & 1u) ? g_xd.simple[0xF] & 7u : 7u, g_xd.simple[0x10] & 255u, textures},
        {((tf >> 16) & 255u) / 255.0f, ((tf >> 8) & 255u) / 255.0f, (tf & 255u) / 255.0f, (tf >> 24) / 255.0f},
        {(fog & 255u) / 255.0f, ((fog >> 8) & 255u) / 255.0f, ((fog >> 16) & 255u) / 255.0f, 0},
        {g_xd.fog.params[0], g_xd.fog.params[1], (f32)g_xd.fog.mode, (f32)g_xd.fog.enable},
        {(g_xd.simple[BLEND_COLOR] >> 24u) / 255.0f},
        {{0}}, {0}, {{0}}, {{0}}, {0}
    };
    if (vp) {
        vals.blend_alpha[1] = vp->Width;
        vals.blend_alpha[2] = vp->Height;
        vals.blend_alpha[3] = width;
        memcpy(vals.points, &g_xd.point.min_size, sizeof(f32));
        memcpy(vals.points + 1, &g_xd.point.max_size, sizeof(f32));
        if (!(vals.points[1] > 0)) vals.points[1] = 64.0f;
        if (!(vals.points[0] >= 0 && vals.points[0] <= vals.points[1])) vals.points[0] = 1.0f;
        if (!g_xd.point.max_size && !g_xd.point.min_size) vals.points[0] = 1.0f;
    }
    /* Table modes use projected W for depth. The SDK supplies start/end
     * or density, while raw NV097 fog methods already carry coefficients. */
    const u32 *table = g_xd.table_fog;
    if (table[0] == 1u && table[1] - 1u < 3u) {
        memcpy(vals.fog_params, table + 2, 2 * sizeof(f32));
        if (table[1] != 3u) memcpy(vals.fog_params, table + 4, sizeof(f32));
        vals.fog_params[2] = (f32)table[1];
        vals.fog_params[3] = 2.0f;
    }
    if (program) {
        memcpy(vals.ps_words, program, sizeof vals.ps_words);
        /* The XDK runtime picks a PROJECT2D stage's lookup from the texture set on it: a cube map is sampled as a cube
         * (CUBEMAP) by the reflection vector in its texture coordinates, not as a flat face. */
        for (u32 s = 0; s < 4u; s++)
            if ((textures & (16u << s)) && ((vals.ps_words[54] >> (5u * s)) & 31u) == 1u) vals.ps_words[54] += 2u << (5u * s);
        for (u32 i = 0; i < 18u; i++) {
            u32 word = i < 16u ? 10u + i : 43u + (i - 16u);
            u32 mapping = program[57u + i / 8u] >> (4u * (i % 8u)) & 15u;
            if (mapping < 8u && (g_xd.ps_written & (1u << mapping))) vals.ps_words[word] = g_xd.ps_const[mapping];
        }
    }
    for (u32 stage = 0; stage < 4u; stage++) {
        const u32 *st = g_xd.tss[stage];
        u32 words[] = {st[12], st[14], st[15], st[13], st[16], st[18], st[19], (st[17] & 255u) | ((st[20] & 15u) << 8)};
        memcpy(vals.stages[stage], words, sizeof words);
        memcpy(vals.bump[stage], st + 22u, sizeof vals.bump[stage]);
        vals.ps_scale[stage][0] = !(textures & 0x100u) && tex[stage].w ? 1.0f / (f32)tex[stage].w : 1.0f;
        vals.ps_scale[stage][1] = !(textures & 0x100u) && tex[stage].h ? 1.0f / (f32)tex[stage].h : 1.0f;
        memcpy(vals.ps_scale[stage] + 2u, st + 26u, 2u * sizeof(u32));
    }
    if (s_gv_state > 0) return gv_constants(&vals);
    if (s_constants_valid && !memcmp(&vals, &s_constants, sizeof vals)) return 1;
    if (FAILED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)s_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return 0;
    memcpy(m.pData, &vals, sizeof vals);
    ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)s_cb, 0);
    s_constants = vals;
    s_constants_valid = 1;
    return 1;
}
