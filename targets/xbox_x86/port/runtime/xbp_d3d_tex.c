/* D3D8's textures on the host (xbp_d3d.h): a texture's mip chain decoded from guest memory into a host texture, found
 * again by its Data, Format and Size words and its bytes' hash. Swizzled
 * formats use Morton order, DXT1/3/5 go up as BC1/2/3, palette
 * textures through the stage's palette. A format not decoded here draws untextured (counted).
 *
 * Nearest existing: targets/gamecube_ppc/port/runtime/gc_gx_texcache.c (the GameCube's texture cache, its formats). */
#include <windows.h>
#include <emmintrin.h>
#include <stdlib.h>
#include <string.h>
#include "xbp_d3d.h"
#include "present.h"
#include "xbp_hook.h"
#define XBP_WRITTEN_STATE
#include "xbp_d3d_written.h"
#include "xbp_late.h"

#define TEX_CACHE 2048u
/* --xbox-write-watch on: below this size a byte compare with the snapshot is cheaper than asking the watch per bind. */
#define WW_MIN_BYTES 16384u

typedef struct TexEnt {
    u32 data, fmt, size, pal, frame, bytes; /* bytes: xbp_tex_bytes, which the first three fix */
    u64 hash;
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
    u8 *snapshot;
    u32 snapshot_bytes, seen; /* seen: xbp_written_gen() when hash last matched the bytes */
    const u8 *src, *pal_src;  /* the host pages `seen` speaks for: a guest remap moves them */
    u32 false_dirty;          /* generations in which the watch said written and the bytes were the same */
} TexEnt;

static TexEnt s_cache[TEX_CACHE];
static u32 s_snapshot_bytes;
static u32 s_sx[4096], s_sy[4096], s_decoded;
static u8 *s_rgba;
static size_t s_rgba_cap;

void xbp_tex_new_frame(void) { xbp_written_frame(); }

/* Every byte equal: four compares to a branch. */
static int same_bytes(const u8 *a, const u8 *b, size_t n)
{
    for (; n >= 64u; a += 64, b += 64, n -= 64u) {
        const __m128i *x = (const __m128i *)a, *y = (const __m128i *)b;
        __m128i p = _mm_cmpeq_epi8(_mm_loadu_si128(x), _mm_loadu_si128(y));
        __m128i q = _mm_cmpeq_epi8(_mm_loadu_si128(x + 1), _mm_loadu_si128(y + 1));
        __m128i r = _mm_cmpeq_epi8(_mm_loadu_si128(x + 2), _mm_loadu_si128(y + 2));
        __m128i s = _mm_cmpeq_epi8(_mm_loadu_si128(x + 3), _mm_loadu_si128(y + 3));
        if (_mm_movemask_epi8(_mm_and_si128(_mm_and_si128(p, q), _mm_and_si128(r, s))) != 0xFFFF) return 0;
    }
    return !memcmp(a, b, n);
}

/* Reuse the original texture hash only after byte equality. This avoids the
 * serial multiply chain on static textures while keeping the add-on hash
 * contract. The palette's 1024 bytes follow the texels, as in the hash.
 * Tiny textures and allocation failures use the full hash. */
static void texture_snapshot(TexEnt *e, const u8 *src, u32 bytes, const u8 *pal)
{
    u32 all = bytes + (pal ? 1024u : 0);
    if (all < 256u || all > XBP_RAM_SIZE - s_snapshot_bytes) return;
    e->snapshot = (u8 *)malloc(all);
    if (!e->snapshot) return;
    memcpy(e->snapshot, src, bytes);
    if (pal) memcpy(e->snapshot + bytes, pal, 1024u);
    e->snapshot_bytes = all;
    s_snapshot_bytes += all;
}

static int snapshot_same(const TexEnt *e, const u8 *src, u32 bytes, const u8 *pal)
{
    return e->snapshot && e->snapshot_bytes == bytes + (pal ? 1024u : 0) && same_bytes(e->snapshot, src, bytes) &&
           (!pal || same_bytes(e->snapshot + bytes, pal, 1024u));
}

static void texture_release(TexEnt *e)
{
    s_snapshot_bytes -= e->snapshot_bytes;
    free(e->snapshot);
    if (e->srv) ID3D11ShaderResourceView_Release(e->srv);
    if (e->tex) ID3D11Texture2D_Release(e->tex);
}

u32 xbp_tex_bytes(const XbpTexInfo *t)
{
    if (t->cube) return 6u * xbp_cube_stride(t);
    return t->swizzled || t->dxt ? xbp_level_offset(t, t->levels) : t->pitch * t->h;
}

static u64 hash_bytes(const u8 *p, size_t n, u64 h)
{
    size_t i = 0;
    for (; i + 8u <= n; i += 8u) {
        u64 v;
        memcpy(&v, p + i, 8);
        h = (h ^ v) * 0x100000001B3ull;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

static u32 cache_index(u32 data, u32 format, u32 size, u32 palette)
{
    u32 key = data ^ (format * 0x9E3779B1u) ^ (size * 0x85EBCA77u) ^ (palette * 0xC2B2AE3Du);
    key ^= key >> 16;
    key *= 0x7FEB352Du;
    key ^= key >> 15;
    return key % TEX_CACHE;
}

/* The NV2A's swizzle: x and y bits interleaved, x first, the larger side's bits on top */
static void swizzle_tables(u32 w, u32 h)
{
    u32 mx = 0, my = 0, bit = 1, mb = 1;
    for (int done = 0; !done; bit <<= 1) {
        done = 1;
        if (bit < w) mx |= mb, mb <<= 1, done = 0;
        if (bit < h) my |= mb, mb <<= 1, done = 0;
    }
    for (u32 v = 0; v < w; v++) {
        u32 o = 0, k = v;
        for (u32 m = 1; m && k; m <<= 1)
            if (mx & m) o |= (k & 1u) ? m : 0, k >>= 1;
        s_sx[v] = o;
    }
    for (u32 v = 0; v < h; v++) {
        u32 o = 0, k = v;
        for (u32 m = 1; m && k; m <<= 1)
            if (my & m) o |= (k & 1u) ? m : 0, k >>= 1;
        s_sy[v] = o;
    }
}

static u32 expand(u32 v, u32 bits) { return bits >= 8u ? v : (v << (8u - bits)) | (v >> (2u * bits - 8u)); }

#include "xbp_d3d_bc.h"

static void decode_blocks(const XbpTexInfo *t, const u8 *src, u8 *out)
{
    u32 bytes = t->dxt == 1u ? 8u : 16u, pitch = t->w * 4u;
    for (u32 y = 0; y < t->h; y += 4u) {
        for (u32 x = 0; x < t->w; x += 4u, src += bytes) {
            u32 w = t->w - x, h = t->h - y;
            bc_block(src, t->dxt, out + y * pitch + x * 4u, pitch, w < 4u ? w : 4u, h < 4u ? h : 4u);
        }
    }
}

/* One texel as ARGB; ok cleared for a format not decoded */
static u32 texel(u32 code, const u8 *p, const u32 *pal, int *ok)
{
    u32 v = p[0], a, r, g, b;
    switch (code) {
    case 0x00: case 0x13: return 0xFF000000u | v * 0x010101u;
    case 0x01: case 0x1B: return v * 0x01010101u;
    case 0x19: case 0x1F: return v << 24 | 0xFFFFFFu;
    case 0x0B: return pal ? pal[v] : 0xFFFFFFFFu;
    default: break;
    }
    if (code == 0x06 || code == 0x12 || code == 0x07 || code == 0x1E || code == 0x3A || code == 0x3F || code == 0x3B ||
        code == 0x40 || code == 0x3C || code == 0x41) {
        memcpy(&v, p, 4);
        if (code == 0x07 || code == 0x1E) return v | 0xFF000000u;
        if (code == 0x3A || code == 0x3F) return (v & 0xFF00FF00u) | (v >> 16 & 255u) | (v & 255u) << 16;
        if (code == 0x3B || code == 0x40) return (v & 255u) << 24 | (v >> 8 & 255u) << 16 | (v >> 16 & 255u) << 8 | v >> 24;
        if (code == 0x3C || code == 0x41) return (v & 255u) << 24 | v >> 8;
        return v;
    }
    v = (u32)p[0] | (u32)p[1] << 8;
    switch (code) {
    case 0x28: return 0xFF000000u | v;
    case 0x1A: case 0x20: return (v >> 8) << 24 | (v & 255u) * 0x010101u;
    case 0x02: case 0x10: case 0x03: case 0x1C:
        a = (code == 0x02 || code == 0x10) ? ((v >> 15) ? 255u : 0) : 255u;
        r = expand(v >> 10 & 31u, 5), g = expand(v >> 5 & 31u, 5), b = expand(v & 31u, 5);
        return a << 24 | r << 16 | g << 8 | b;
    case 0x04: case 0x1D:
        return (v >> 12) * 0x11u << 24 | (v >> 8 & 15u) * 0x11u << 16 | (v >> 4 & 15u) * 0x11u << 8 | (v & 15u) * 0x11u;
    case 0x05: case 0x11:
        return 0xFF000000u | expand(v >> 11, 5) << 16 | expand(v >> 5 & 63u, 6) << 8 | expand(v & 31u, 5);
    default: *ok = 0; return 0xFFFFFFFFu;
    }
}

static u32 yuv_byte(int value)
{
    value /= 256;
    return value < 0 ? 0u : value > 255 ? 255u : (u32)value;
}

/* Packed 4:2:2 texels share chroma across two horizontal pixels. */
static u32 yuv_texel(const u8 *pair, u32 x, u32 code)
{
    u32 yuy2 = code == 0x24u;
    int y = 298 * ((int)pair[(x & 1u) * 2u + (1u - yuy2)] - 16);
    int u = (int)pair[yuy2] - 128, v = (int)pair[2u + yuy2] - 128;
    return 0xFF000000u | yuv_byte(y + 409 * v + 128) << 16 |
           yuv_byte(y - 100 * u - 208 * v + 128) << 8 | yuv_byte(y + 516 * u + 128);
}

static int decode_level(const XbpTexInfo *t, const u8 *src, const u32 *pal, u8 *rgba)
{
    u32 bpp = t->bpp / 8u;
    int ok = 1, yuv = t->fmt == 0x24u || t->fmt == 0x25u;
    if (t->dxt) return decode_blocks(t, src, rgba), 1;
    if (yuv && (t->swizzled || ((t->w + 1u) / 2u) * 4u > t->pitch)) return 0;
    if (t->swizzled) swizzle_tables(t->w, t->h);
    for (u32 y = 0; y < t->h && ok; y++) {
        for (u32 x = 0; x < t->w && ok; x++) {
            size_t off = t->swizzled ? (size_t)(s_sx[x] | s_sy[y]) * bpp : (size_t)y * t->pitch + (size_t)x * bpp;
            u32 v = yuv ? yuv_texel(src + (size_t)y * t->pitch + (x & ~1u) * 2u, x, t->fmt) :
                          texel(t->fmt, src + off, pal, &ok);
            u8 *o = rgba + ((size_t)y * t->w + x) * 4u;
            o[0] = (u8)(v >> 16), o[1] = (u8)(v >> 8), o[2] = (u8)v, o[3] = (u8)(v >> 24);
        }
    }
    return ok;
}

static ID3D11ShaderResourceView *upload(TexEnt *e, const XbpTexInfo *t, const u8 *src, const u32 *pal)
{
    D3D11_TEXTURE2D_DESC d = {0};
    D3D11_SUBRESOURCE_DATA sd[6 * 13] = {{0}}; /* up to 4096 .. 1 per face */
    u32 faces = t->cube ? 6u : 1u, stride = t->cube ? xbp_cube_stride(t) : 0;
    u32 levels = t->swizzled || t->dxt ? t->levels : 1u;
    size_t need = 0, used = 0;
    int bc = t->dxt && !(t->w & 3u) && !(t->h & 3u);
    int linear = (t->fmt == 0x12u || t->fmt == 0x1Eu) && t->pitch >= t->w * 4u;
    if (!levels || !((t->w | t->h) >> (levels - 1u))) return NULL;
    d.Width = t->w, d.Height = t->h, d.MipLevels = levels, d.ArraySize = faces, d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    if (t->cube) d.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (bc) d.Format = t->dxt == 1 ? DXGI_FORMAT_BC1_UNORM : t->dxt == 3 ? DXGI_FORMAT_BC2_UNORM : DXGI_FORMAT_BC3_UNORM;
    else if (linear) d.Format = t->fmt == 0x12u ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_B8G8R8X8_UNORM;
    else {
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        /* Allocate once. All subresource pointers must survive until CreateTexture2D. */
        for (u32 l = 0; l < levels; l++) {
            u32 w = t->w >> l, h = t->h >> l;
            need += (size_t)(w ? w : 1u) * (h ? h : 1u) * 4u * faces;
        }
        if (need > s_rgba_cap) {
            free(s_rgba);
            if ((s_rgba = (u8 *)malloc(need)) == NULL) return s_rgba_cap = 0, NULL;
            s_rgba_cap = need;
        }
    }
    for (u32 face = 0; face < faces; face++) {
        XbpTexInfo level = *t;
        for (u32 l = 0; l < levels; l++) {
            D3D11_SUBRESOURCE_DATA *sub = &sd[face * levels + l];
            const u8 *p = src + face * stride + xbp_level_offset(t, l);
            if (bc || linear) {
                sub->pSysMem = p;
                sub->SysMemPitch = bc ? ((level.w + 3u) / 4u) * (t->dxt == 1u ? 8u : 16u) : t->pitch;
            } else {
                if (!decode_level(&level, p, pal, s_rgba + used)) return NULL;
                sub->pSysMem = s_rgba + used, sub->SysMemPitch = level.w * 4u;
                used += (size_t)level.w * level.h * 4u;
            }
            if (level.w > 1u) level.w >>= 1;
            if (level.h > 1u) level.h >>= 1;
        }
    }
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, sd, &e->tex))) return NULL;
    if (FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)e->tex, NULL, &e->srv))) {
        ID3D11Texture2D_Release(e->tex);
        return NULL;
    }
    s_decoded++;
    return e->srv;
}

void *xbp_tex_srv(u32 res, u32 stage)
{
    XbpTexHead h;
    xbp_tex_head(res, &h);
    return xbp_tex_view(&h, stage);
}

void *xbp_tex_view(const XbpTexHead *head, u32 stage)
{
    const XbpTexInfo t = head->t;
    const u32 res = head->res, fmtw = head->format, sizew = head->size;
    TexEnt *e = NULL, *victim = NULL, replacement;
    const u8 *src, *pal = NULL;
    u32 pal_data = 0, bytes, k;
    u64 h;
    if (!head->ok || (t.cube && (t.w != t.h || (!t.swizzled && !t.dxt))) || t.w > 4096u || t.h > 4096u ||
        (!t.swizzled && !t.dxt && t.pitch < t.w * (t.bpp / 8u))) {
        if (res) g_xd.skipped_fmt++;
        return NULL;
    }
    if (!t.data && (res == g_xd.backbuffer || res == g_xd.depth)) return NULL;
    if (t.fmt == 0x0B && g_xd.pal[stage & 3u]) {
        pal_data = rd32(g_xd.pal[stage & 3u] + 4u) & XBP_RAM_MASK;
        pal = xbp_ram(XBP_KSEG | pal_data, 1024u);
    }
    k = cache_index(t.data, fmtw, sizew, pal_data);
    for (u32 i = 0; i < 16u; i++, k = (k + 1u) % TEX_CACHE) {
        TexEnt *c = &s_cache[k];
        if (c->srv && c->data == t.data && c->fmt == fmtw && c->size == sizew && c->pal == pal_data) { e = c; break; }
        if (!c->srv) { victim = c; break; }
        if (!victim || (g_xd.frames - c->frame) > (g_xd.frames - victim->frame)) victim = c;
    }
    bytes = e ? e->bytes : xbp_tex_bytes(&t);
    if (!bytes || bytes > XBP_RAM_SIZE - t.data) return NULL;
    if ((src = xbp_ram(XBP_KSEG | t.data, bytes)) == NULL) return NULL;
    /* A title can stream successive pictures into a single allocation
     * between draws. A frame number is only an eviction hint. So every
     * bind proves its bytes: unwritten since they last matched, or equal
     * to the snapshot, or hashed again. */
    u32 now = xbp_written_gen();
    int watched = bytes >= WW_MIN_BYTES && xbp_watch_on();
    /* Repeated small binds share one OS check per harvest interval. Match every byte, including
     * a palette if present. Streaming into the same address never relies on a frame-number hint. */
    int repeat = e && watched && s_coalesce && e->seen == now && e->snapshot && bytes <= WW_MIRROR_MAX;
    int clean = !repeat && e && watched && e->src == src && e->pal_src == pal &&
                !xbp_written(src, bytes, e->seen) && (!pal || !xbp_written(pal, 1024u, e->seen));
    if (clean || (e && snapshot_same(e, src, bytes, pal))) h = e->hash;
    else {
        h = hash_bytes(src, bytes, 0xCBF29CE484222325ull);
        if (pal) h = hash_bytes(pal, 1024u, h);
    }
#ifndef XBP_GPU_REPLAY
    /* Keep overrides out of the retail cache so changes of style and removal
     * take effect on the next bind, including another bind in this frame. */
    if (xbp_tex_hook) {
        ID3D11ShaderResourceView *view = xbp_tex_hook(h, t.w, t.h, t.fmt, pad_art_style());
        if (view) return view;
    }
#endif
    if (e && e->hash == h) {
        /* Mirror a small texture only after reuse. Also keep the existing false-dirty fallback. */
        if (!e->snapshot && ((watched && s_coalesce && bytes <= WW_MIRROR_MAX && e->seen == now) ||
            (!clean && (!watched || (e->seen < now && ++e->false_dirty > 2u))))) texture_snapshot(e, src, bytes, pal);
        e->frame = g_xd.frames, e->seen = now, e->src = src, e->pal_src = pal;
        return e->srv;
    }
    replacement = (TexEnt){.data = t.data, .fmt = fmtw, .size = sizew, .pal = pal_data, .frame = g_xd.frames, .bytes = bytes,
                           .hash = h, .seen = now, .src = src, .pal_src = pal};
    u64 xt = xl_io_begin();
    int uploaded = upload(&replacement, &t, src, (const u32 *)pal) != NULL;
    xl_end(e ? XL_TEX_UPDATE : XL_TEX_CREATE, xt);
    if (!uploaded) {
        g_xd.skipped_fmt++;
        return NULL;
    }
    if (!e) e = victim;
    texture_release(e);
    *e = replacement;
    return e->srv;
}

/* The Scrubber's: the content hash of the texture behind a bound view, as xbp_tex_hook is given it. replaced: the view is
 * not this cache's own, so a hook answered for it, and the hash is made again from the bytes. */
u64 xbp_tex_key(const XbpTexHead *head, u32 stage, const void *srv, int *replaced)
{
    const XbpTexInfo *t = &head->t;
    const u8 *src, *pal = NULL;
    u32 bytes;
    u64 h;
    *replaced = 0;
    for (u32 i = 0; i < TEX_CACHE; i++)
        if (s_cache[i].srv && s_cache[i].srv == srv) return s_cache[i].hash;
    *replaced = 1;
    bytes = head->ok ? xbp_tex_bytes(t) : 0;
    if (!bytes || bytes > XBP_RAM_SIZE - t->data || (src = xbp_ram(XBP_KSEG | t->data, bytes)) == NULL) return 0;
    if (t->fmt == 0x0B && g_xd.pal[stage & 3u]) pal = xbp_ram(XBP_KSEG | (rd32(g_xd.pal[stage & 3u] + 4u) & XBP_RAM_MASK), 1024u);
    h = hash_bytes(src, bytes, 0xCBF29CE484222325ull);
    return pal ? hash_bytes(pal, 1024u, h) : h;
}

/* Every restore of guest memory (rewind, saved state, online repair) comes here: nothing uploaded before it stays. */
void rw_texture_clear(void)
{
    xbp_gv_forget();
    for (u32 i = 0; i < TEX_CACHE; ++i) texture_release(&s_cache[i]);
    memset(s_cache, 0, sizeof s_cache);
}
