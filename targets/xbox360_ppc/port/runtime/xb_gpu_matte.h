/* Kameo draws a separate untextured black quad at each cinematic edge.
 * Keep the inner edge at its fitted position. Extend the original triangles
 * to the target edge so their blend, fade and write mask still apply. */
static int cinematic_matte(unsigned prim, const XbShader *vs, const ProjectionInput *in, float ratio)
{
    if (ratio <= 1 || prim != 4 || s_vs_addr != 0x8206dd30u || s_ps_addr != 0x8206e620u ||
        !in || !in->rows || in->count != 6 || vs->n_inputs != 2 || !screen_ortho(s_const[0]) ||
        s_vp.x || s_vp.y || s_vp.w != s_game_w || s_vp.h != s_game_h || xb_rs(40)) return 0;
    const float *v[6];
    BackdropRect box;
    for (unsigned i = 0; i < 6; ++i) {
        unsigned row = in->indices ? in->indices[i] : i;
        if (row >= in->nrows) return 0;
        v[i] = in->rows + (size_t)row * 8;
        if (v[i][4] || v[i][5] || v[i][6]) return 0;
    }
    if (!fill_cell(v, prim, &box) || box.left > 0.5f || box.right < s_game_w - 0.5f) return 0;
    int top = box.top <= 0.5f;
    if (!top && box.bottom < s_game_h - 0.5f) return 0;
    float inner = top ? box.bottom : s_game_h - box.top;
    if (inner < 1 || inner > 0.25f * s_game_h) return 0;
    float fit = 1 / ratio;
    float scale = fit + (1 - fit) * 0.5f * s_game_h / inner;
    if (scale * s_tgt_h > D3D11_VIEWPORT_BOUNDS_MAX) return 0;
    s_matte_scale = scale;
    s_matte_offset = top ? 0 : 1 - scale;
    return 1;
}
