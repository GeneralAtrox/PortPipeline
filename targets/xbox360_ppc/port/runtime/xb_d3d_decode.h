/* xb_d3d_tex.h, a texture's guest bytes decoded to host texels (one translation unit with xb_d3d.c, for its state; here for the 400-line cap) */

typedef struct { u32 x, y; } XbBlockOrigin;

/* The base level of a packed 2D texture starts 16 texels along its shorter dimension, with square storage using X.
 * Compare the dimensions rounded to powers of two, as in Xenia's GetPackedMipOffset. */
static XbBlockOrigin packed_base_origin(u32 w, u32 h, u32 bw)
{
    XbBlockOrigin origin = {0};
    u32 height = 1;
    while (height < h) height <<= 1;
    if (w > height) origin.y = 16 / bw;
    else origin.x = 16 / bw;
    return origin;
}

#include "xb_d3d_texel.h"

/* One face (or the only image) of w x h texels from base, rows pitch texels apart, into rgba: the slot's format, byte order and swizzle.
 * This is the reference route, texel by texel (XB_TEX_FAST=0 selects it); decode_image below picks it or the fast route */
static void decode_image_ref(u32 *rgba, u32 base, u32 w, u32 h, u32 pitch, u32 tiled, u32 fmt, u32 endian, u32 swz, u32 bw, u32 bpb, XbBlockOrigin origin, u32 signed_lanes)
{
    u32 x, y;
    for (y = 0; y < h; y += bw)
        for (x = 0; x < w; x += bw) {
            u32 bx = origin.x + x / bw, by = origin.y + y / bw, rowb = pitch / bw;
            u32 at = base + (tiled ? tiled_block(bx, by, rowb, bpb) : by * rowb + bx) * bpb, c[16], a[16], m;
            if (bw == 1) {
                if (signed_lanes) {
                    texel_signed((float *)rgba + 4 * ((size_t)y * w + x), fmt, bpb, at, endian, swz, signed_lanes);
                    continue;
                }
                u32 v = gpu_word(at & ~3u, endian), px;
                if (bpb == 1) v = (v >> (8 * (at & 3))) & 255, c[0] = v | v << 8 | v << 16 | v << 24;
                else if (bpb == 2) {
                    v = (v >> (8 * (at & 2))) & 0xffff;
                    c[0] = fmt == 4 ? rgb565(v) | 0xff000000u
                         : fmt == 3 ? ((v & 31) * 255 / 31) | (((v >> 5) & 31) * 255 / 31) << 8 | (((v >> 10) & 31) * 255 / 31) << 16 | (v >> 15 ? 0xff000000u : 0)
                         : fmt == 15 ? (v & 15) * 17 | ((v >> 4) & 15) * 17 << 8 | ((v >> 8) & 15) * 17 << 16 | (v >> 12) * 17 << 24
                         : (v & 255) | ((v >> 8) & 255) << 8 | 0xff000000u;   /* 10: two bytes */
                } else c[0] = fmt == 7 ? ((v & 1023) >> 2) | (((v >> 10) & 1023) >> 2) << 8 | (((v >> 20) & 1023) >> 2) << 16 | (v >> 30) * 85 << 24 : v;
                px = 0;
                for (m = 0; m < 4; m++) {   /* the slot's swizzle: 0..3 a component, 4 zero, 5 one */
                    u32 sel = (swz >> (3 * m)) & 7;
                    px |= (sel < 4 ? (c[0] >> (8 * sel)) & 255 : sel == 5 ? 255 : 0) << (8 * m);
                }
                rgba[(size_t)y * w + x] = px;
                continue;
            }
            if (fmt == 18) dxt_colours(gpu_word(at, endian), gpu_word(at + 4, endian), (gpu_word(at, endian) & 0xffff) <= (gpu_word(at, endian) >> 16), c);
            else if (fmt == 49) {   /* DXN: two DXT5 alpha blocks, x then y */
                dxt_alpha(gpu_word(at, endian), gpu_word(at + 4, endian), a);
                dxt_alpha(gpu_word(at + 8, endian), gpu_word(at + 12, endian), c);
                for (m = 0; m < 16; m++) c[m] = a[m] | c[m] << 8 | 0xff000000u;
            } else {
                dxt_colours(gpu_word(at + 8, endian), gpu_word(at + 12, endian), 0, c);
                if (fmt == 19) for (m = 0; m < 16; m++) a[m] = ((gpu_word(at + 4 * (m >> 3), endian) >> (4 * (m & 7))) & 15) * 17;
                else dxt_alpha(gpu_word(at, endian), gpu_word(at + 4, endian), a);
                for (m = 0; m < 16; m++) c[m] = (c[m] & 0xffffff) | a[m] << 24;
            }
            for (m = 0; m < 16; m++) {
                u32 px = 0, q, tx = x + (m & 3), ty = y + (m >> 2);
                if (tx >= w || ty >= h) continue;
                if (signed_lanes) {
                    texel_float((float *)rgba + 4 * ((size_t)ty * w + tx), c[m], 0x8888u, swz, signed_lanes);
                    continue;
                }
                for (q = 0; q < 4; q++) {
                    u32 sel = (swz >> (3 * q)) & 7;
                    px |= (sel < 4 ? (c[m] >> (8 * sel)) & 255 : sel == 5 ? 255 : 0) << (8 * q);
                }
                rgba[(size_t)ty * w + tx] = px;
            }
        }
}

/* The fast decoder specializes the word loads by byte order and decodes a block once for all its texels. */
static __forceinline void decode_core(u32 *rgba, u32 base, u32 w, u32 h, u32 pitch, u32 tiled, u32 fmt, u32 swz, u32 bw, u32 bpb, XbBlockOrigin origin, const u32 e, u32 signed_lanes)
{
    XbSwz t;
    u32 x, y, rowb = pitch / bw;
    swz_init(&t, swz);
    if (bw == 1) {
        for (y = 0; y < h; y++) {
            u32 by = origin.y + y;
            u32 *dst = rgba + (size_t)y * w, row0 = base + by * rowb * bpb;
            for (x = 0; x < w; x++) {
                u32 bx = origin.x + x;
                u32 at = tiled ? base + tiled_block(bx, by, rowb, bpb) * bpb : row0 + bx * bpb;
                if (signed_lanes) texel_signed((float *)rgba + 4 * ((size_t)y * w + x), fmt, bpb, at, e, swz, signed_lanes);
                else dst[x] = swz_apply(&t, texel_c(fmt, bpb, at, e));
            }
        }
        return;
    }
    for (y = 0; y < h; y += 4)
        for (x = 0; x < w; x += 4) {
            u32 bx = origin.x + x / 4, by = origin.y + y / 4, c[16], a[16], m, r, q;
            u32 at = base + (tiled ? tiled_block(bx, by, rowb, bpb) : by * rowb + bx) * bpb;
            u32 w0 = gw(raw_at(at), e), w1 = gw(raw_at(at + 4), e), w2 = 0, w3 = 0;
            if (bpb == 16) w2 = gw(raw_at(at + 8), e), w3 = gw(raw_at(at + 12), e);
            if (fmt == 18) dxt_colours(w0, w1, (w0 & 0xffff) <= (w0 >> 16), c);
            else if (fmt == 49) {   /* DXN: two DXT5 alpha blocks, x then y */
                dxt_alpha(w0, w1, a);
                dxt_alpha(w2, w3, c);
                for (m = 0; m < 16; m++) c[m] = a[m] | c[m] << 8 | 0xff000000u;
            } else {
                dxt_colours(w2, w3, 0, c);
                if (fmt == 19) for (m = 0; m < 16; m++) a[m] = (((m >> 3) ? w1 : w0) >> (4 * (m & 7)) & 15) * 17;
                else dxt_alpha(w0, w1, a);
                for (m = 0; m < 16; m++) c[m] = (c[m] & 0xffffff) | a[m] << 24;
            }
            if (signed_lanes) {
                for (m = 0; m < 16; m++) {
                    u32 tx = x + (m & 3), ty = y + (m >> 2);
                    if (tx < w && ty < h) texel_float((float *)rgba + 4 * ((size_t)ty * w + tx), c[m], 0x8888u, swz, signed_lanes);
                }
            } else if (x + 4 <= w && y + 4 <= h) {
                for (r = 0; r < 4; r++) {
                    u32 *dst = rgba + (size_t)(y + r) * w + x;
                    for (q = 0; q < 4; q++) dst[q] = swz_apply(&t, c[r * 4 + q]);
                }
            } else
                for (m = 0; m < 16; m++) {
                    u32 tx = x + (m & 3), ty = y + (m >> 2);
                    if (tx < w && ty < h) rgba[(size_t)ty * w + tx] = swz_apply(&t, c[m]);
                }
        }
}

static void decode_image_fast(u32 *rgba, u32 base, u32 w, u32 h, u32 pitch, u32 tiled, u32 fmt, u32 endian, u32 swz, u32 bw, u32 bpb, XbBlockOrigin origin, u32 signed_lanes)
{
    switch (endian & 3u) {
    case 0: decode_core(rgba, base, w, h, pitch, tiled, fmt, swz, bw, bpb, origin, 0, signed_lanes); break;
    case 1: decode_core(rgba, base, w, h, pitch, tiled, fmt, swz, bw, bpb, origin, 1, signed_lanes); break;
    case 3: decode_core(rgba, base, w, h, pitch, tiled, fmt, swz, bw, bpb, origin, 3, signed_lanes); break;
    default: decode_core(rgba, base, w, h, pitch, tiled, fmt, swz, bw, bpb, origin, 2, signed_lanes); break;
    }
}

/* XB_TEX_FAST=0 keeps the reference route (read once) */
static void decode_image(u32 *rgba, u32 base, u32 w, u32 h, u32 pitch, u32 tiled, u32 fmt, u32 endian, u32 swz, u32 bw, u32 bpb, XbBlockOrigin origin, u32 signed_lanes)
{
    static int fast = -1;
    if (fast < 0) {
        const char *e = getenv("XB_TEX_FAST");
        fast = !(e && e[0] == '0');
    }
    if (fast) decode_image_fast(rgba, base, w, h, pitch, tiled, fmt, endian, swz, bw, bpb, origin, signed_lanes);
    else decode_image_ref(rgba, base, w, h, pitch, tiled, fmt, endian, swz, bw, bpb, origin, signed_lanes);
}
