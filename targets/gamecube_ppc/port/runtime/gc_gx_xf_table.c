/* The XF state GPU draws read, as rows of a table the vertex shader indexes with each vertex's draw number. Draws that
 * differ only in matrices, lights, materials or projection then share one D3D draw.
 *
 * A record is one row: the row numbers (16 bits each) of the draw's position, normal, texture and post matrices, lights
 * and registers. Only the rows a draw uses are stored, and a part equal to the last one stored is named again. The
 * comparison is with the words themselves, so a restored machine state needs no notice.
 *
 * Nearest existing: gc_gx_pass.c shares TEV constants between the display pass's draws the same way. */
#include <string.h>
#include "gc_gx_xf_gpu.h"
#include "gc_gx_display.h"

#define BANK_ROWS 66u /* the last position matrix starts at row 63 */
#define REG_ROWS 10u
#define LIGHT_ROWS 32u
#define DRAW_ROWS (4u * BANK_ROWS + LIGHT_ROWS + REG_ROWS + 1u)

/* One light in the shader's layout. The axis and specular coefficients
 * are invariant across vertices. Keep raw k too, as RGB and alpha may
 * select different diffuse and attenuation modes for the same light. */
typedef struct XfLight {
    f32 pos[3];
    u32 rgba;
    f32 axis[3], a0;
    f32 k[3], a1;
    f32 spec[3], a2;
} XfLight;

typedef struct Bank {
    u32 at, lo, count; /* table row of matrix row lo; count 0: nothing stored */
    u32 copy[BANK_ROWS * 4];
} Bank;

static Bank s_pos, s_normal, s_tex, s_post;
static struct { u32 at, valid, masks[3], words[8][16]; } s_lights;
static struct { u32 at, valid, words[REG_ROWS][4]; } s_regs;
static u32 s_rows, s_record, s_record_valid, s_last[4];

int gx_xf_table_room(void) { return s_rows + DRAW_ROWS <= GX_XF_ROWS; }

void gx_xf_table_reset(void)
{
    s_rows = 0;
    s_pos.count = s_normal.count = s_tex.count = s_post.count = 0;
    s_lights.valid = s_regs.valid = s_record_valid = 0;
}

/* Matrix rows lo .. lo + n - 1 (words each) as table rows. The result plus a matrix row number is its table row,
 * modulo 65536. */
static u32 store(Bank *b, u32 (*rows)[4], const u32 *memory, u32 lo, u32 n, u32 words)
{
    const u32 *src = memory + lo * words;
    if (lo >= b->lo && lo + n <= b->lo + b->count &&
        !memcmp(b->copy + (lo - b->lo) * words, src, n * words * sizeof *src)) return b->at - b->lo;
    b->at = s_rows, b->lo = lo, b->count = n;
    memcpy(b->copy, src, n * words * sizeof *src);
    if (words == 4) memcpy(rows[s_rows], src, n * sizeof *rows);
    else
        for (u32 i = 0; i < n; i++) {
            u32 *row = rows[s_rows + i];
            row[0] = src[3 * i], row[1] = src[3 * i + 1], row[2] = src[3 * i + 2], row[3] = 0;
        }
    s_rows += n;
    return b->at - lo;
}

static void pack_light(XfLight *out, const u32 *src, int attenuated, int spec)
{
    XfLight l = {0};
    l.rgba = src[3];
    memcpy(l.pos, src + 10, sizeof l.pos);
    if (attenuated) {
        memcpy(l.axis, src + 13, sizeof l.axis);
        gx_xf_light_unit(l.axis);
        memcpy(l.k, src + 7, sizeof l.k);
        memcpy(&l.a0, src + 4, sizeof l.a0);
        memcpy(&l.a1, src + 5, sizeof l.a1);
        memcpy(&l.a2, src + 6, sizeof l.a2);
        if (spec) {
            memcpy(l.spec, l.k, sizeof l.spec);
            gx_xf_light_unit(l.spec);
        }
    }
    *out = l;
}

static u32 lights(u32 (*rows)[4])
{
    u32 masks[3] = {0}, same; /* used, attenuated, specular */
    for (u32 i = 0; i < 4; ++i) {
        u32 ctrl = g_gx.xf[0x100e + i];
        if (!(ctrl & 2u)) continue;
        u32 mask = (ctrl >> 2 & 15u) | (ctrl >> 7 & 240u);
        masks[0] |= mask;
        if (ctrl & 512u) masks[1] |= mask;
        if ((ctrl >> 9 & 3u) == 1 && (ctrl >> 7 & 3u)) masks[2] |= mask;
    }
    if (!masks[0]) return 0;
    same = s_lights.valid && !memcmp(masks, s_lights.masks, sizeof masks);
    for (u32 j = 0; same && j < 8; ++j)
        if (masks[0] >> j & 1u) same = !memcmp(s_lights.words[j], g_gx.xf + 0x600 + 16 * j, sizeof s_lights.words[j]);
    if (same) return s_lights.at;
    s_lights.at = s_rows, s_lights.valid = 1;
    memcpy(s_lights.masks, masks, sizeof masks);
    memcpy(s_lights.words, g_gx.xf + 0x600, sizeof s_lights.words);
    for (u32 j = 0; masks[0] >> j; ++j, s_rows += 4)
        if (masks[0] >> j & 1u) pack_light((XfLight *)rows[s_rows], s_lights.words[j], masks[1] >> j & 1, masks[2] >> j & 1);
    return s_lights.at;
}

static u32 registers(u32 (*rows)[4], const D3D11_VIEWPORT *vp, int fx, int fy)
{
    const u32 *xf = g_gx.xf;
    u32 r[REG_ROWS][4];
    f32 view[8] = {vp->TopLeftX, vp->TopLeftY, vp->Width * 0.5f, vp->Height * 0.5f, fx ? -1.f : 1.f, fy ? -1.f : 1.f, 1, 0};
    if (gx_display_rt) gx_xf_projection(view + 6, view + 7);
    memcpy(r[0], xf + 0x1020, 6 * sizeof(u32)); /* and the first half of row 1 */
    r[1][2] = xf[0x1026];
    r[1][3] = (xf[0x1009] & 3u) | (xf[0x103f] & 15u) << 4 | (xf[0x1012] & 1u) << 8;
    memcpy(r[2], xf + 0x100a, 8 * sizeof(u32));
    memcpy(r[4], view, sizeof view);
    memcpy(r[6], xf + 0x1040, 8 * sizeof(u32));
    memcpy(r[8], xf + 0x1050, 8 * sizeof(u32));
    if (s_regs.valid && !memcmp(r, s_regs.words, sizeof r)) return s_regs.at;
    s_regs.at = s_rows, s_regs.valid = 1;
    memcpy(s_regs.words, r, sizeof r);
    memcpy(rows[s_rows], r, sizeof r);
    s_rows += REG_ROWS;
    return s_regs.at;
}

/* The position matrix rows the vertices name, and the texture matrix rows of the active generators that use one */
static void used_rows(const GxIn *in, u32 count, u32 pos[2], u32 tex[2])
{
    u32 active = 0, n = g_gx.xf[0x103f] & 15u, vcd = g_gx.cp[0x50];
    for (u32 t = 0; t < 8 && t < n; t++) {
        u32 type = g_gx.xf[0x1040 + t] >> 4 & 7u;
        if (type != 2 && type != 3) active |= 1u << t;
    }
    pos[0] = tex[0] = 63, pos[1] = tex[1] = 0;
    for (u32 i = 0; i < count; i++) {
        u32 m = in[i].pnmtx;
        if (m < pos[0]) pos[0] = m;
        if (m > pos[1]) pos[1] = m;
        for (u32 t = 0; active >> t; t++) {
            if (!(active >> t & 1u)) continue;
            m = in[i].texmtx[t];
            if (m < tex[0]) tex[0] = m;
            if (m > tex[1]) tex[1] = m;
        }
        if (!(vcd & 0x1ffu)) break; /* no index in the vertices: all as MATRIXINDEX_A/B say */
    }
}

static u32 post_rows(u32 (*rows)[4])
{
    u32 lo = 63, hi = 0, n = g_gx.xf[0x103f] & 15u;
    if (!(g_gx.xf[0x1012] & 1u) || !n) return 0;
    for (u32 t = 0; t < 8 && t < n; t++) {
        u32 m = g_gx.xf[0x1050 + t] & 63u;
        if (m < lo) lo = m;
        if (m > hi) hi = m;
    }
    if (hi > 61) lo = 0, hi = 61; /* the rows wrap within their bank */
    return store(&s_post, rows, g_gx.xf + 0x500, lo, hi - lo + 3u, 4);
}

u32 gx_xf_record(u32 (*rows)[4], const GxIn *in, u32 count, const D3D11_VIEWPORT *vp, int fx, int fy)
{
    u32 pos[2], tex[2], record[4] = {0}, base;
    used_rows(in, count, pos, tex);
    base = store(&s_pos, rows, g_gx.xf, pos[0], pos[1] - pos[0] + 3u, 4);
    record[0] = base & 0xffffu;
    if ((g_gx.xf[0x100e] | g_gx.xf[0x100f] | g_gx.xf[0x1010] | g_gx.xf[0x1011]) & 2u) {
        u32 lo = pos[0], hi = pos[1]; /* normal rows are the position rows modulo 32 */
        if ((lo ^ hi) & 32u) lo = 0, hi = 31;
        else lo &= 31u, hi &= 31u;
        base = store(&s_normal, rows, g_gx.xf + 0x400, lo, hi - lo + 3u, 3);
        record[0] |= base << 16;
    }
    if (tex[0] <= tex[1]) record[1] = store(&s_tex, rows, g_gx.xf, tex[0], tex[1] - tex[0] + 3u, 4) & 0xffffu;
    record[1] |= post_rows(rows) << 16;
    record[2] = lights(rows) | registers(rows, vp, fx, fy) << 16;
    if (s_record_valid && !memcmp(record, s_last, sizeof record)) return s_record;
    memcpy(s_last, record, sizeof record);
    memcpy(rows[s_rows], record, sizeof record);
    s_record = s_rows++, s_record_valid = 1;
    return s_record;
}
