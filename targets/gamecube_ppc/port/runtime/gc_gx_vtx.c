/* A draw's vertices read as CP's descriptor says: the vertex descriptor (CP 0x50 VCD_LO, 0x60 VCD_HI) gives each
 * attribute absent, direct, or an 8- or 16-bit index into its array (CP 0xa0 + n base, 0xb0 + n stride); the attribute
 * table the draw names (CP 0x70/0x80/0x90 + vat, VAT A/B/C) gives its components, format and fixed-point shift. The
 * stream's order is the hardware's: matrix indices, position, normal, colour 0, colour 1, texture coordinates 0..7.
 * Indexed attributes are read big-endian from guest memory. The attributes of a draw are worked out once, into a list
 * that every vertex then follows.
 *
 * Nearest existing: gc_gx_state.c's gx_vertex_size walks the same layout for sizes only. */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "gc_gx_fcap.h"

static u32 be16(const u8 *p) { return _byteswap_ushort(*(const u16 *)p); }
static u32 be32(const u8 *p) { return _byteswap_ulong(*(const u32 *)p); }
static u32 comp_size(u32 fmt) { return fmt <= 1u ? 1u : fmt <= 3u ? 2u : 4u; }

/* One component: u8, s8, u16, s16 (each scaled by 2^-shift) or f32 */
static __forceinline f32 comp(const u8 *p, u32 fmt, f32 scale)
{
    union { u32 w; f32 f; } v;
    switch (fmt) {
    case 0: return p[0] * scale;
    case 1: return (s8)p[0] * scale;
    case 2: return (f32)be16(p) * scale;
    case 3: return (s16)be16(p) * scale;
    default: v.w = be32(p); return v.f;
    }
}

static u32 color_size(u32 fmt)
{
    static const u32 k[8] = {2, 3, 4, 2, 3, 4, 4, 4};
    return k[fmt & 7u];
}

/* A colour in one of the six formats into RGBA */
static void color(const u8 *p, u32 fmt, u8 *o)
{
    u32 v;
    switch (fmt) {
    case 0: /* RGB565 */
        v = be16(p);
        o[0] = (u8)((v >> 11 & 31u) << 3 | (v >> 13 & 7u)), o[1] = (u8)((v >> 5 & 63u) << 2 | (v >> 9 & 3u));
        o[2] = (u8)((v & 31u) << 3 | (v >> 2 & 7u)), o[3] = 255;
        break;
    case 1: case 2: /* RGB888, RGB888x */
        o[0] = p[0], o[1] = p[1], o[2] = p[2], o[3] = 255;
        break;
    case 3: /* RGBA4444 */
        v = be16(p);
        o[0] = (u8)((v >> 12 & 15u) * 17u), o[1] = (u8)((v >> 8 & 15u) * 17u), o[2] = (u8)((v >> 4 & 15u) * 17u);
        o[3] = (u8)((v & 15u) * 17u);
        break;
    case 4: /* RGBA6666 */
        v = (u32)p[0] << 16 | (u32)p[1] << 8 | p[2];
        for (int i = 0; i < 4; i++) {
            u32 c = v >> (18 - 6 * i) & 63u;
            o[i] = (u8)(c << 2 | c >> 4);
        }
        break;
    default: /* RGBA8888 */
        o[0] = p[0], o[1] = p[1], o[2] = p[2], o[3] = p[3];
        break;
    }
}

/* Each texture coordinate's VAT word (0 A, 1 B, 2 C) and bit positions of its element count, format and shift */
static const struct { u8 which, cnt, fmt, frac; } k_tex[8] = {{0, 21, 22, 25}, {1, 0, 1, 4}, {1, 9, 10, 13}, {1, 18, 19, 22},
                                                             {1, 27, 28, 0}, {2, 5, 6, 9}, {2, 14, 15, 18}, {2, 23, 24, 27}};

/* Normals are fixed point with a sign bit's worth less range unsigned: U8 / 128, S8 / 64, U16 / 32768, S16 / 16384 */
static const f32 k_nscale[4] = {0.0078125f, 0.015625f, 0.000030517578125f, 0.00006103515625f};

/* How an attribute is written: the common formats by themselves, then any numbers and any colour */
enum { ROW, F32X3, F32X2, S16X3, S16X2, NUMBERS, RGBA8, COLOR, TANGENTS };

typedef struct Attr {
    u32 kind, mode;       /* mode 1: in the stream, 2: an 8-bit index, 3: a 16-bit index */
    u32 arr, size, limit; /* the array an index looks in, the bytes it must hold, the first index gx_mem has to check */
    u32 fmt, n;
    u32 out, has, bit;    /* the field of GxIn, and the byte and bit that say it was there */
    f32 scale;
    u32 base, step;
    const u8 *data;       /* the array in host memory */
} Attr;

enum { ATTRS = 1 + 8 + 1 + 3 + 2 + 8 };
typedef struct Layout {
    u32 key[5], count;
    Attr attr[ATTRS];
} Layout;

static Attr *add(Layout *l, u32 kind, u32 mode, u32 size, u32 out)
{
    Attr *a = &l->attr[l->count++];
    memset(a, 0, sizeof *a);
    a->kind = kind, a->mode = mode, a->size = size, a->out = out, a->has = offsetof(GxIn, has);
    return a;
}

static void add_numbers(Layout *l, u32 mode, u32 arr, u32 fmt, u32 n, f32 scale, u32 out, u32 has, u32 bit)
{
    u32 kind = fmt > 3u && n > 1u ? n == 3u ? F32X3 : F32X2 : fmt == 3u && n > 1u ? n == 3u ? S16X3 : S16X2 : NUMBERS;
    Attr *a = add(l, kind, mode, n * comp_size(fmt), out);
    a->arr = arr, a->fmt = fmt, a->n = n, a->scale = scale, a->has = has, a->bit = bit;
}

/* The normal: with binormal and tangent nine components, by one index or (VAT A bit 31) one index each */
static void add_normal(Layout *l, u32 mode, u32 word)
{
    u32 fmt = word >> 10 & 7u, cs = comp_size(fmt);
    f32 scale = fmt < 4u ? k_nscale[fmt] : 1.0f;
    if (!(word >> 9 & 1u)) {
        add_numbers(l, mode, 1, fmt, 3, scale, offsetof(GxIn, nrm), offsetof(GxIn, has), 1);
        return;
    }
    Attr *a = add(l, TANGENTS, mode, 9u * cs, 0);
    a->arr = 1, a->fmt = fmt, a->scale = scale;
    a->n = mode != 1u && word >> 31 ? 3 : 1;
}

static void lay_out(Layout *l)
{
    const u32 lo = l->key[0], hi = l->key[1], *va = l->key + 2;
    u32 mode;
    l->count = 0;
    if (lo & 1u) add(l, ROW, 1, 1, offsetof(GxIn, pnmtx));
    for (u32 t = 0; t < 8; t++)
        if (lo >> (1 + t) & 1u) add(l, ROW, 1, 1, offsetof(GxIn, texmtx) + t);
    if ((mode = lo >> 9 & 3u) != 0)
        add_numbers(l, mode, 0, va[0] >> 1 & 7u, va[0] & 1u ? 3u : 2u, 1.0f / (f32)(1u << (va[0] >> 4 & 31u)),
                    offsetof(GxIn, pos), offsetof(GxIn, has), 0);
    if ((mode = lo >> 11 & 3u) != 0) add_normal(l, mode, va[0]);
    for (u32 c = 0; c < 2; c++) {
        u32 fmt = va[0] >> (14 + 4 * c) & 7u;
        if ((mode = lo >> (13 + 2 * c) & 3u) == 0) continue;
        Attr *a = add(l, fmt > 4u ? RGBA8 : COLOR, mode, color_size(fmt), offsetof(GxIn, col) + 4 * c);
        a->arr = 2 + c, a->fmt = fmt, a->bit = 2u << c;
    }
    for (u32 t = 0; t < 8; t++) {
        u32 w = va[k_tex[t].which];
        if ((mode = hi >> (2 * t) & 3u) != 0)
            add_numbers(l, mode, 4 + t, w >> k_tex[t].fmt & 7u, (w >> k_tex[t].cnt & 1u) + 1u,
                        1.0f / (f32)(1u << (w >> k_tex[t].frac & 31u)), offsetof(GxIn, tex) + t * sizeof(f32[2]),
                        offsetof(GxIn, has_tex), 1u << t);
    }
}

/* Where the array is now, and how far an index can go without leaving memory. A recording wants every read, and a
 * translated REL address (gc_ram_read) says nothing about the ones after it. */
static void find_array(Attr *a)
{
    a->base = g_gx.cp[0xA0u + a->arr], a->step = g_gx.cp[0xB0u + a->arr];
    a->data = gx_recording() ? NULL : gx_mem(a->base, a->size);
    a->limit = 0;
    if (a->data && a->data == gc_mem1 + (a->base & 0x3FFFFFFFu) && a->step < 0x10000u)
        a->limit = a->step ? ((u32)(gc_mem1 + GC_MEM1_SIZE - a->data) - a->size) / a->step + 1u : 0x10000u;
}

/* The bytes of one attribute; NULL if its index points outside memory */
static __forceinline const u8 *attr_ptr(const Attr *a, const u8 **cur, u32 size)
{
    const u8 *p = *cur;
    u32 idx;
    if (a->mode == 1u) {
        *cur += size;
        return p;
    }
    idx = a->mode == 2u ? p[0] : be16(p);
    *cur += a->mode - 1u;
    return idx < a->limit ? a->data + idx * a->step : gx_mem(a->base + idx * a->step, size);
}

static __forceinline void put(const u8 *p, u32 n, u32 fmt, u32 size, f32 scale, f32 *o)
{
    o[0] = comp(p, fmt, scale);
    if (n > 1u) o[1] = comp(p + size, fmt, scale);
    if (n > 2u) o[2] = comp(p + 2u * size, fmt, scale);
}

static __forceinline void put_singles(const u8 *p, u32 n, void *out)
{
    u32 *o = (u32 *)out;
    o[0] = be32(p), o[1] = be32(p + 4);
    if (n > 2u) o[2] = be32(p + 8);
}

/* The normal, binormal and tangent. With an index each, the k-th vector is the k-th of its index's element. */
static const u8 *put_tangents(const Attr *a, const u8 *cur, GxIn *o)
{
    const u8 *vec[3] = {NULL, NULL, NULL}, *p;
    u32 cs = comp_size(a->fmt);
    if (a->n == 1u) {
        if ((p = attr_ptr(a, &cur, a->size)) != NULL)
            for (u32 k = 0; k < 3; k++) vec[k] = p + 3u * k * cs;
    } else
        for (u32 k = 0; k < 3; k++)
            if ((p = attr_ptr(a, &cur, 3u * (k + 1u) * cs)) != NULL) vec[k] = p + 3u * k * cs;
    if (vec[0]) put(vec[0], 3, a->fmt, cs, a->scale, o->nrm), o->has |= 1u;
    if (vec[1] && vec[2]) {
        for (u32 k = 0; k < 2; k++) put(vec[k + 1], 3, a->fmt, cs, a->scale, o->nbt[k]);
        o->has |= 8u;
    }
    return cur;
}

void gx_vtx_decode(u32 vat, u32 count, const u8 *data, GxIn *in)
{
    static Layout l; /* no attribute at all, as its zero key says */
    u32 mia = g_gx.xf[0x1018], mib = g_gx.xf[0x1019];
    u32 key[5] = {g_gx.cp[0x50] & 0x1FFFFu, g_gx.cp[0x60] & 0xFFFFu, g_gx.cp[0x70 + (vat & 7u)], g_gx.cp[0x80 + (vat & 7u)],
                  g_gx.cp[0x90 + (vat & 7u)]};
    const u8 *cur = data, *p;
    GxIn none;
    memset(&none, 0, sizeof none);
    none.pnmtx = (u8)(mia & 63u);
    for (u32 t = 0; t < 8; t++) none.texmtx[t] = (u8)((t < 4 ? mia >> (6 + 6 * t) : mib >> (6 * (t - 4))) & 63u);
    /* Direct XYZ floats with optional RGBA8 and ST floats need no list. */
    if ((key[0] & ~0x2000u) == 0x200u && (key[2] & 15u) == 9u && (!(key[0] & 0x2000u) || (key[2] >> 14 & 7u) == 5u) &&
        (!key[1] || (key[1] == 1u && (key[2] >> 21 & 15u) == 9u))) {
        none.has = key[0] & 0x2000u ? 2 : 0, none.has_tex = key[1] ? 1 : 0;
        for (GxIn *o = in; o < in + count; o++) {
            *o = none;
            put_singles(cur, 3, o->pos), cur += 12;
            if (none.has) memcpy(o->col[0], cur, 4), cur += 4;
            if (none.has_tex) put_singles(cur, 2, o->tex[0]), cur += 8;
        }
        return;
    }
    if (memcmp(l.key, key, sizeof key)) {
        memcpy(l.key, key, sizeof key);
        lay_out(&l);
    }
    const Attr *end = l.attr + l.count;
    for (Attr *a = l.attr; a < end; a++)
        if (a->mode != 1u) find_array(a);
    for (GxIn *o = in; o < in + count; o++) {
        *o = none;
        for (const Attr *a = l.attr; a < end; a++) {
            u8 *out = (u8 *)o + a->out;
            if (a->kind == TANGENTS) {
                cur = put_tangents(a, cur, o);
                continue;
            }
            if ((p = attr_ptr(a, &cur, a->size)) == NULL) continue;
            switch (a->kind) {
            case ROW: *out = *p & 63u; break;
            case F32X3: put_singles(p, 3, out); break;
            case F32X2: put_singles(p, 2, out); break;
            case S16X3: put(p, 3, 3, 2, a->scale, (f32 *)out); break;
            case S16X2: put(p, 2, 3, 2, a->scale, (f32 *)out); break;
            case NUMBERS: put(p, a->n, a->fmt, comp_size(a->fmt), a->scale, (f32 *)out); break;
            case RGBA8: memcpy(out, p, 4); break;
            default: color(p, a->fmt, out); break;
            }
            ((u8 *)o)[a->has] |= (u8)a->bit;
        }
    }
}
