/* CE's transformed, lit triangles already use the PowerVR screen space.
 * Build one TA strip per triangle in host scratch storage. The TA parser
 * consumes these synchronously on Flip or a read from the back buffer.
 * CE submits both scene geometry and later overlays to the same target. */
#ifndef DC_CE_PRIMITIVES_H
#define DC_CE_PRIMITIVES_H
#include "clip.h"
enum { CE_LIST_WORDS = 512 * 1024 };
typedef struct { u32 words[CE_LIST_WORDS], used; } CeList;
static CeList ce_opaque, ce_translucent, ce_punch;

static void begin_primitives(void)
{
    ce_opaque.used = ce_translucent.used = ce_punch.used = 0;
}

static u32 rs(u32 index, u32 fallback)
{
    return render_state[index].set ? render_state[index].value : fallback;
}

static u32 ts(u32 index, u32 fallback)
{
    return stage_state[0][index].set ? stage_state[0][index].value : fallback;
}

static u32 tex_size(u32 dim)
{
    u32 n = 0;
    while ((8u << n) < dim) n++;
    return n;
}

static int texture_words(u32 *tsp, u32 *tcw)
{
    const struct CeTexture *t = &textures[(bound_texture[0] - texture_base) / 8u];
    const u32 *d = t->desc;
    u32 w = d[3], h = d[2];
    if (t->locked || d[21] != 16 || w < 8 || h < 8 || (w & (w-1)) || (h & (h-1))) return 0;
    u32 format;
    if (d[22] == 0xf800) format = 1;
    else if (d[22] == 0x7c00) format = (d[19] & 0x81u) == 0x80u ? 1u : 0u;
    else if (d[22] == 0x0f00) format = 2;
    else return 0;
    *tcw = ((t->address & 0x7fffffu) >> 3) | (format << 27);
    if (d[19] & 0x80u) {
        *tcw |= 1u << 30; /* vector quantized */
        if (d[26] & 0x400000u) *tcw |= 1u << 31;
    } else *tcw |= 1u << 26; /* row-major surface */
    *tsp |= (tex_size(w) << 3) | tex_size(h);
    if (!(d[19] & 1u)) *tsp |= 1u << 19;
    if (ts(16, 1) == 2 || ts(17, 1) == 2) *tsp |= 1u << 13;
    for (u32 i = 0; i < 2; i++) {
        u32 address = ts(13 + i, ts(12, 1));
        if (address == 3) *tsp |= 1u << (16 - i);
        if (address == 2) *tsp |= 1u << (18 - i);
    }
    u32 color = ts(1, 4), alpha = ts(4, 2);
    if (color == 4) { /* MODULATE */
        if (alpha == 3) *tsp |= 1u << 19;
        *tsp |= (alpha == 2 ? 1u : 3u) << 6;
    } else if (color != 2) return 0; /* SELECTARG1 */
    return 1;
}

/* D3DDP_MULTIMATRIX uses the low byte of the LVERTEX reserved word as
 * a matrix index. The title folds clip-to-screen scale and offset into
 * the matrix, whose columns hold a control word, x*w, y*w and w. */
static void project_multi(CePoint *out, const u32 *v, u32 matrices)
{
    const f32 *m = ce_span(matrices + 64u * (v[3] & 255u), 64);
    f32 x = port_tx_u2f(v[0]), y = port_tx_u2f(v[1]), z = port_tx_u2f(v[2]);
    f32 p[4];
    for (int i = 1; i <= 3; i++) p[i] = x*m[i] + y*m[i+4] + z*m[i+8] + m[i+12];
    out->x = p[1];
    out->y = p[2];
    out->w = p[3];
}

/* The MM lighting table is indexed by the signed dot product in
 * four-byte units. Negative indices occupy the upper (ambient) half. */
static u32 multi_color(const u32 *mm, const u32 *v)
{
    const f32 *light = ce_span(mm[2] + 16u * (v[3] & 255u), 16);
    f32 dot = light[1] * port_tx_u2f(v[3] & ~255u) + light[2] * port_tx_u2f(v[4]) + light[3] * port_tx_u2f(v[5]);
    s32 value = dot >= 255 ? 255 : dot <= -256 ? -256 : dot == dot ? (s32)dot : 0;
    return *(const u32 *)ce_span(mm[3] + ((u32)value & 0x1fcu), 4);
}

static void project_lit(CePoint *out, const u32 *v)
{
    f32 p[4] = {port_tx_u2f(v[0]), port_tx_u2f(v[1]), port_tx_u2f(v[2]), 1};
    for (int j = 1; j <= 3; j++) {
        f32 q[4];
        const f32 *m = transform[j];
        for (int i = 0; i < 4; i++) q[i] = p[0]*m[i] + p[1]*m[i+4] + p[2]*m[i+8] + p[3]*m[i+12];
        memcpy(p, q, sizeof p);
    }
    out->x = (f32)viewport_desc[1]*p[3] + (p[3] + p[0])*0.5f*(f32)viewport_desc[3];
    out->y = (f32)viewport_desc[2]*p[3] + (p[3] - p[1])*0.5f*(f32)viewport_desc[4];
    out->w = p[3];
}

static u32 draw_primitives(const PortTcArgs *args, int indexed)
{
    const u32 *r = args->r;
    u32 count = args->s[4], n = indexed ? args->s[6] : count;
    u32 flags = args->s[indexed ? 7 : 5];
    int multi = indexed && (flags & 0x40u) && (r[2] == 0x1e2 || r[2] == 0x112);
    if (r[1] != 4 || (!multi && r[2] != 0x1e2 && r[2] != 0x1c4) || (!multi && n % 3) ||
        count > 65536 || n > CE_LIST_WORDS / 8)
        goto unsupported_draw;
    if (!n) return 0;
    const u32 *mm = multi ? ce_span(r[3], 16) : NULL;
    if (mm && (!mm[1] || (r[2] == 0x112 && (!mm[2] || !mm[3])))) goto unsupported_draw;
    const u32 *vertices = ce_span(mm ? mm[0] : r[3], count * 32u);
    const u16 *indices = indexed ? ce_span(args->s[5], n * 2u) : NULL;
    static const u32 depth[] = {7, 0, 4, 2, 6, 1, 5, 3, 7}; /* Z to reciprocal W */
    u32 z = rs(7, 1) ? rs(23, 4) : 8, cull = rs(22, 3);
    if (z >= _countof(depth) || cull > 3) goto unsupported_draw;
    u32 isp = depth[z] << 29;
    if (cull > 1) isp |= (5u - cull) << 27;
    if (!rs(14, 1)) isp |= 1u << 26;
    u32 tsp = (2u << 22) | (1u << 20) | (4u << 8), tcw = 0;
    u32 pcw = 0x80000000u | (rs(9, 2) == 2 ? 2u : 0u);
    if (bound_texture[0] && ts(1, 4) != 1) {
        pcw |= 8;
        if (!texture_words(&tsp, &tcw)) goto unsupported_draw;
        if (rs(29, 0)) pcw |= 4;
    }
    CeList *list = &ce_opaque;
    if (rs(27, 0)) {
        u32 src = rs(19, 2), dst = rs(20, 1);
        if (src == 9 || src == 10) src -= 6; /* DESTCOLOR, INVDESTCOLOR */
        if (src < 1 || src > 8 || dst < 1 || dst > 8) goto unsupported_draw;
        tsp |= ((src - 1) << 29) | ((dst - 1) << 26);
        list = &ce_translucent;
        pcw |= PVRX_LIST_TRANSLUCENT << 24;
    } else if (rs(15, 0)) {
        list = &ce_punch;
        pcw |= PVRX_LIST_PUNCH << 24;
    } else tsp |= 1u << 29;
    if (8u + n * 8u > CE_LIST_WORDS - list->used) goto unsupported_draw;
    u32 *out = list->words + list->used;
    const u32 header[8] = {pcw, isp, tsp, tcw};
    memcpy(out, header, sizeof header);
    out += 8;
    CePoint strip[3] = {0};
    u32 length = 0;
    for (u32 i = 0; i < n; i++) {
        u32 index = indices ? indices[i] : i;
        if (multi && index == 0xffffu) {
            length = 0;
            continue;
        }
        if (index >= count) return (u32)E_INVALIDARG;
        const u32 *v = vertices + index * 8u;
        if (r[2] == 0x1c4) {
            out[0] = i % 3 == 2 ? 0xf0000000u : 0xe0000000u;
            out[1] = v[0];
            out[2] = v[1];
            out[3] = v[3];
            out[4] = v[6];
            out[5] = v[7];
            out[6] = v[4];
            out[7] = v[5];
            out += 8;
            continue;
        }
        CePoint *p = &strip[2];
        if (mm) project_multi(p, v, mm[1]);
        else project_lit(p, v);
        p->u = port_tx_u2f(v[6]);
        p->v = port_tx_u2f(v[7]);
        p->color = r[2] == 0x112 ? multi_color(mm, v) : v[4];
        p->offset = r[2] == 0x112 ? 0 : v[5];
        if (length >= 2) {
            if (out > list->words + CE_LIST_WORDS - 48) goto unsupported_draw;
            out = clip_triangle(out, strip, length & 1u);
        }
        strip[0] = strip[1];
        strip[1] = strip[2];
        length++;
        if (!multi && length == 3) length = 0;
    }
    list->used = (u32)(out - list->words);
    return 0;
unsupported_draw:
    port_log("Windows CE: draw flags %x source %08x texture %08x\n", flags, r[3], bound_texture[0]);
    port_log("Windows CE: unsupported draw type %u FVF %08x vertices %u indices %u color %u alpha %u\n",
             r[1], r[2], count, indexed ? n : 0, ts(1, 4), ts(4, 2));
    port_exit("unsupported Direct3D primitive or state", PORT_EXIT_FAILED);
    return (u32)E_FAIL;
}

static void submit_list(PvrPass *pass, u32 index, const CeList *list)
{
    pass->start[index] = (u32)(uintptr_t)list->words;
    pass->end[index] = pass->start[index] + list->used * 4u;
}

static u32 end_primitives(void)
{
    if (!ce_opaque.used && !ce_punch.used && !ce_translucent.used) return 0;
    PvrPass pass = {0};
    pass.z_clear = 1;
    submit_list(&pass, PVRX_LIST_OPAQUE, &ce_opaque);
    submit_list(&pass, PVRX_LIST_PUNCH, &ce_punch);
    submit_list(&pass, PVRX_LIST_TRANSLUCENT, &ce_translucent);
    const f32 plane[3][3] = {{0, 0, 0}, {640, 0, 0}, {0, 480, 0}};
    const u32 color[3] = {clear_color, clear_color, clear_color};
    pvr_set_background(plane, color);
    if (!pvr_render(&pass, 1)) {
        port_exit("CE PowerVR render failed", PORT_EXIT_FAILED);
        return (u32)E_FAIL;
    }
    rendered = surface_address[BACK];
    begin_primitives();
    return 0;
}
#endif
