/* The QA snapshot's pixel side: texture stages 0-3 (offset, format, address, control, filter, rect, palette, bump) and
 * the register combiners, from the bound D3DPIXELSHADERDEF word for word or compiled from the fixed-function
 * texture-stage states as the XDK runtime does. A PROJECT2D stage holding a cube map samples it as CUBE_MAP.
 * Nearest existing: xbp_d3d_constants.h feeds the same words to the kit's Direct3D 11 combiner shader. */
#include <string.h>
#include "xbp_nv097.h"

#define SIMPLE(m) g_xd.simple[((m) - 0x300u) / 4u]
enum {
    R_ZERO = 0, R_C0 = 1, R_FOG = 3, R_V0 = 4, R_V1 = 5, R_T0 = 8, R_R0 = 0xC, R_R1 = 0xD, R_SUM = 0xE,
    ALPHA = 0x10, M_INV = 1 << 5, M_EXPAND = 2 << 5, M_NEG = 7 << 5, ONE = M_INV
};
enum { TOP_NONE = 0, TOP_2D = 1, TOP_3D = 2, TOP_CUBE = 3, TOP_BUMP = 6, TOP_BUMP_LUM = 7 };

static u32 s_cube, s_volume, s_bound; /* per stage bits, from the textures */

static u32 min_filter(u32 min, u32 mip)
{
    /* Match the kit sampler (xbp_d3d_buffers.h): linear within each
     * level, with MIPFILTER selecting the level interpolation. */
    if (min >= 4u) return 7u; /* quincunx, gaussian: CONVOLUTION_2D_LOD0 */
    return mip == 0u ? 2u : mip == 1u ? 4u : 6u;
}

static void stage_texture(u32 s)
{
    const u32 *st = g_xd.tss[s];
    u32 res = g_xd.tex[s], pal = g_xd.pal[s], fmt, levels, aniso, minlod;
    XbpTexInfo t;
    f32x bias;
    if (!res || !xbp_tex_info(res, &t) || !t.data) {
        xbq_state(NV_TEX(NV_TEXTURE_CONTROL0, s), 0);
        return;
    }
    s_bound |= 1u << s;
    s_cube |= t.cube ? 1u << s : 0;
    /* xbp_tex_bytes captures just the mip chain. Embedded NV2A borders would
     * double the stored dimensions, so source any border from BORDER_COLOR. */
    fmt = xbp_texture_format(res) | (1u << 3);
    s_volume |= ((fmt >> 4) & 15u) == 3u ? 1u << s : 0;
    if (!(fmt & 3u)) fmt |= 1u; /* DMA A: every context addresses the UMA */
    levels = t.levels ? t.levels : 1u;
    aniso = st[8] >= 8u ? 3u : st[8] >= 4u ? 2u : st[8] >= 2u ? 1u : 0;
    minlod = st[7] < levels ? st[7] : levels - 1u;
    memcpy(&bias, &st[6], 4);
    xbq_ram(t.data & XBP_RAM_MASK, xbp_tex_bytes(&t));
    xbq_state(NV_TEX(NV_TEXTURE_OFFSET, s), t.data & XBP_RAM_MASK);
    xbq_state(NV_TEX(NV_TEXTURE_FORMAT, s), fmt);
    xbq_state(NV_TEX(NV_TEXTURE_ADDRESS, s), (st[0] & 15u) | ((st[1] & 15u) << 8) | ((st[2] & 15u) << 16));
    xbq_state(NV_TEX(NV_TEXTURE_CONTROL0, s), (1u << 30) | (minlod << 26) | (((levels - 1u) & 0xFFFu) << 14) |
              (aniso << 4) | ((st[11] & 4u) ? 4u : 0) | (st[9] & 3u));
    xbq_state(NV_TEX(NV_TEXTURE_CONTROL1, s), t.swizzled ? 0 : t.pitch << 16);
    xbq_state(NV_TEX(NV_TEXTURE_FILTER, s), ((u32)(s32)(bias * 256.0f) & 0x1FFFu) | (min_filter(st[4], st[5]) << 16) |
              ((st[3] >= 4u ? 4u : 2u) << 24) | (st[10] & 0xF0000000u));
    xbq_state(NV_TEX(NV_TEXTURE_IMAGE_RECT, s), (t.w << 16) | (t.h & 0xFFFFu));
    xbq_state(NV_TEX(NV_TEXTURE_BORDER_COLOR, s), st[29]);
    if (t.fmt == 0x0Bu && pal && xbp_ram(pal, 8u)) {
        u32 len = rd32(pal) >> 30, at = rd32(pal + 4u) & XBP_RAM_MASK;
        xbq_ram(at, (256u >> len) * 4u);
        xbq_state(NV_TEX(NV_TEXTURE_PALETTE, s), (at & ~63u) | (len << 2));
    }
}

void xbq_textures(void)
{
    s_cube = s_volume = s_bound = 0;
    for (u32 s = 0; s < 4u; s++) {
        const u32 *st = g_xd.tss[s];
        stage_texture(s);
        if (s == 3u) continue; /* stage s's BUMPENV* states drive the dependent stage s + 1 */
        xbq_states(NV_TEX(NV_TEXTURE_BUMP_MAT, s + 1u), st + 22, 4u);
        xbq_state(NV_TEX(NV_TEXTURE_BUMP_SCALE, s + 1u), st[26]);
        xbq_state(NV_TEX(NV_TEXTURE_BUMP_OFFSET, s + 1u), st[27]);
    }
}

/* The XDK runtime's cube rule for a PROJECT2D stage (xbp_d3d_constants.h) */
static u32 stage_programs(u32 modes)
{
    for (u32 s = 0; s < 4u; s++)
        if ((s_cube & (1u << s)) && ((modes >> (5u * s)) & 31u) == TOP_2D) modes += 2u << (5u * s);
    return modes;
}

static void program(const u32 *def)
{
    u32 d[XBP_PS_DEF_WORDS];
    memcpy(d, def, sizeof d);
    for (u32 i = 0; i < 18u; i++) { /* SetPixelShaderConstant through C0/C1/final mappings */
        u32 word = i < 16u ? 10u + i : 43u + (i - 16u), map = def[57u + i / 8u] >> (4u * (i % 8u)) & 15u;
        if (map < 8u && (g_xd.ps_written & (1u << map))) d[word] = g_xd.ps_const[map];
    }
    /* The native program returns saturate(r[12]) for an omitted final stage.
     * NV097 needs an explicit output: D = R0.rgb, G = R0.a. */
    if (!(d[8] | d[9])) {
        d[8] = R_R0;
        d[9] = (u32)(R_R0 | ALPHA) << 8;
    }
    xbq_states(NV_COMBINER_ALPHA_ICW, d, 8u);
    xbq_state(NV_SPECULAR_FOG_CW0, d[8]);
    xbq_state(NV_SPECULAR_FOG_CW1, d[9]);
    xbq_states(NV_COMBINER_FACTOR0, d + 10, 8u);
    xbq_states(NV_COMBINER_FACTOR1, d + 18, 8u);
    xbq_states(NV_COMBINER_ALPHA_OCW, d + 26, 8u);
    xbq_states(NV_COMBINER_COLOR_ICW, d + 34, 8u);
    xbq_state(NV_SHADER_CLIP_PLANE_MODE, d[42]);
    xbq_states(NV_SPECULAR_FOG_FACTOR, d + 43, 2u);
    xbq_states(NV_COMBINER_COLOR_OCW, d + 45, 8u);
    xbq_state(NV_COMBINER_CONTROL, d[53]);
    xbq_state(NV_SHADER_STAGE_PROGRAM, stage_programs(d[54]));
    xbq_state(NV_DOT_RGBMAPPING, d[55]);
    xbq_state(NV_SHADER_OTHER_STAGE_INPUT, d[56]);
}

/* D3DTA_* as a combiner input: DIFFUSE, CURRENT, TEXTURE, TFACTOR, SPECULAR, TEMP; COMPLEMENT, ALPHAREPLICATE */
static u32 arg(u32 a, u32 s, int alpha)
{
    static const u8 reg[6] = {R_V0, R_R0, R_T0, R_C0, R_V1, R_R1};
    u32 r = (a & 15u) < 6u ? reg[a & 15u] : R_ZERO;
    if (r == R_R0 && !s) r = R_V0;
    if (r == R_T0) r += s;
    return r | (alpha || (a & 0x20u) ? ALPHA : 0) | (a & 0x10u ? M_INV : 0);
}

/* One stage's colour (alpha 0) or alpha as A*B + C*D: the input and output words */
static void compile(u32 s, int alpha, u32 *in, u32 *out)
{
    const u32 *st = g_xd.tss[s];
    u32 op = st[alpha ? 16 : 12], a0 = arg(st[alpha ? 17 : 13], s, alpha), a1 = arg(st[alpha ? 18 : 14], s, alpha);
    u32 a2 = arg(st[alpha ? 19 : 15], s, alpha), cur = arg(1u, s, alpha), dst = (st[20] & 15u) == 5u ? R_R1 : R_R0;
    u32 A = a1, B = ONE, C = R_ZERO, D = R_ZERO, shift = 0, sum = 0, blend = 0;
    if (op == 1u || op >= 25u || (alpha && op == 22u)) A = cur; /* DISABLE (alpha), BUMPENVMAP*, alpha DOT3 */
    else switch (op) {
    case 3: A = a2; break;
    case 4: case 5: case 6: B = a2, shift = op == 5u ? 2u : op == 6u ? 4u : 0; break;
    case 7: case 8: case 9: C = a2, D = ONE, sum = 1, shift = op == 8u ? 1u : op == 9u ? 3u : 0; break;
    case 10: C = (a2 & ~M_INV) | ((a2 & M_INV) ? 0 : M_NEG), D = ONE, sum = 1; break;
    case 11: C = a2, D = a1 ^ M_INV, sum = 1; break;
    case 12: blend = R_V0 | ALPHA; break;
    case 13: blend = (s ? R_R0 : R_V0) | ALPHA; break;
    case 14: blend = (R_T0 + s) | ALPHA; break;
    case 15: blend = R_C0 | ALPHA; break;
    case 16: C = a2, D = (R_T0 + s) | ALPHA | M_INV, sum = 1; break;
    case 18: C = a1 | ALPHA, D = a2, sum = 1; break;
    case 19: B = a2, C = a1 | ALPHA, D = ONE, sum = 1; break;
    case 20: C = (a1 | ALPHA) ^ M_INV, D = a2, sum = 1; break;
    case 21: A = a1 ^ M_INV, B = a2, C = a1 | ALPHA, D = ONE, sum = 1; break;
    case 22: A = (a1 & ~M_INV) | M_EXPAND, B = (a2 & ~M_INV) | M_EXPAND; break;
    case 23: B = a2, C = a0, D = ONE, sum = 1; break;
    case 24: A = a0, B = a1, C = a0 ^ M_INV, D = a2, sum = 1; break;
    default: break; /* SELECTARG1, PREMODULATE */
    }
    if (blend) B = blend, C = a2, D = blend ^ M_INV, sum = 1;
    *in = A << 24 | B << 16 | C << 8 | D;
    *out = (sum ? dst << 8 : dst << 4) | (shift << 15);
    if (op == 22u && !alpha) *out |= (1u << 13) | (1u << 19); /* AB dot product, replicated into alpha */
}

/* Fixed function: one combiner per enabled stage, then the final combiner adds specular and fog */
static void fixed(void)
{
    u32 cicw[8] = {0}, cocw[8] = {0}, aicw[8] = {0}, aocw[8] = {0}, factor[8], n = 0, modes = 0, spec, base;
    for (; n < 4u && g_xd.tss[n][12] != 1u; n++) {
        u32 op = g_xd.tss[n][12];
        compile(n, 0, &cicw[n], &cocw[n]);
        compile(n, 1, &aicw[n], &aocw[n]);
        if (op == 22u) aocw[n] = 0; /* DOT3's colour result already fills alpha */
        if ((s_bound & (1u << n)) && !(modes & (31u << (5u * n))))
            modes |= (s_cube & (1u << n) ? TOP_CUBE : s_volume & (1u << n) ? TOP_3D : TOP_2D) << (5u * n);
        if ((op == 25u || op == 26u) && n < 3u) modes |= (op == 25u ? TOP_BUMP : TOP_BUMP_LUM) << (5u * (n + 1u));
    }
    if (!n) { /* stage 0 off: diffuse through */
        cicw[0] = (u32)R_V0 << 24 | (u32)ONE << 16, aicw[0] = (u32)(R_V0 | ALPHA) << 24 | (u32)ONE << 16;
        cocw[0] = aocw[0] = (u32)R_R0 << 4, n = 1;
    }
    for (u32 i = 0; i < 8u; i++) factor[i] = g_xd.tfactor;
    spec = SIMPLE(0x3B8u) != 0;
    base = spec ? R_SUM : R_R0;
    xbq_states(NV_COMBINER_COLOR_ICW, cicw, 8u);
    xbq_states(NV_COMBINER_COLOR_OCW, cocw, 8u);
    xbq_states(NV_COMBINER_ALPHA_ICW, aicw, 8u);
    xbq_states(NV_COMBINER_ALPHA_OCW, aocw, 8u);
    xbq_states(NV_COMBINER_FACTOR0, factor, 8u);
    xbq_state(NV_COMBINER_CONTROL, n);
    if (g_xd.fog.enable) xbq_state(NV_SPECULAR_FOG_CW0, (R_FOG | ALPHA) << 24 | base << 16 | (u32)R_FOG << 8);
    else xbq_state(NV_SPECULAR_FOG_CW0, base);
    xbq_state(NV_SPECULAR_FOG_CW1, (u32)(R_R0 | ALPHA) << 8 | 0x80u); /* G = R0 alpha, specular clamp */
    xbq_state(NV_SHADER_CLIP_PLANE_MODE, 0);
    xbq_state(NV_SHADER_STAGE_PROGRAM, modes);
    xbq_state(NV_DOT_RGBMAPPING, 0);
    xbq_state(NV_SHADER_OTHER_STAGE_INPUT, 0x00210000u); /* stages 2/3 depend on 1/2 */
}

void xbq_combiners(void)
{
    const u32 *def = xbp_ps_definition(g_xd.pshader);
    if (def) program(def);
    else fixed();
}
