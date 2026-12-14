/* Cache decoded GX memory textures by address, format, size, mip count and
 * palette. Recheck image bytes each frame and after a BP 0x66 invalidation.
 * A TLUT load also invalidates the palette hash within the same frame.
 *
 * GPU EFB copies are keyed by guest address. Check the first 64 bytes on
 * each use and the stride-aware footprint once a frame. Before eviction,
 * overlap or reinterpretation, write back only the 32-byte tiles that
 * guest stores and DMA haven't touched. The dirty map distinguishes even
 * stores of identical bytes. The copy format (BP 0x52) is kept as a view the TEV shader applies when it samples the copy (gx_tex_views): an R8 copy
 * read as I8 is its red in every channel, an intensity copy (BP 0x52 bits 15 and 16) its luma, as the hardware's converted
 * bytes would be; the EFB's format when copied (BP 0x43) is kept too: without alpha the copy's alpha is 255, RGBA6 and
 * RGB565 keep their precision (gx_tex_prec).
 *
 * Nearest existing: targets/xbox360_ppc/port/runtime/xb_d3d_tex.h (the Xbox 360's texture cache, by fetch constant). */
#include "gc_rewind_internal.h"
#include <windows.h>
#include <intrin.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gc_gx_display.h"
#include "base.h"
#include "present.h"
#include "gc_gx_fcap.h"

#ifdef GC_REPLAY_TESTS
#define GX_PLANT(n) (gx_replay_plant == (n)) /* plant 6: a copy written back over the game's own tiles */
#else
#define GX_PLANT(n) 0
#endif
#define SLOTS 4096u
#include "gc_rewind_gpu.h"
typedef struct Tex {
    u32 addr, fmt, w, h, tlut, used, tgen;
    u32 checked; /* the frame (and invalidation) it was last checked in */
    int solid;
    u64 hash, phash; /* image and palette bytes */
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
} Tex;


static Tex s_tex[SLOTS];
static EfbTex s_efb[EFB_SLOTS];
u64 gc_efb_pages[GC_MEM1_SIZE >> 12];
static u32 s_frame = 1, s_efb_stale, s_efb_written;
static u32 s_count, s_epoch = 1, s_decodes, s_rehash, s_bad_fmt, s_bad_mem, s_efb_used, s_efb_made, s_flushes;
static ID3D11SamplerState *s_samp[256];
static u8 *s_rgba;
u32 gx_tex_views, gx_tex_prec, gx_tex_solid;

/* BP 0x52's copy format (bits 3..6, the real format t / 2 + (t & 1) * 8; bit 15 intensity) as a view of the colour copy:
 * 0 as copied, 1 R, 2 G, 3 B, 4 A in every channel, 5 R with A, 6 luma, 7 luma with A, 8 G with R as alpha, 9 B with G */
static u32 copy_view(u32 ctl)
{
    static const u8 k_color[16] = {1, 1, 5, 5, 0, 0, 0, 4, 1, 2, 3, 8, 9, 0, 0, 0};
    u32 t = ctl >> 3 & 15u, real = t / 2u + (t & 1u) * 8u;
    static const u8 k_prec[8] = {1, 2, 3, 1, 1, 1, 1, 1}; /* BP 0x43: RGB8, RGBA6, RGB565, Z24, ... */
    u32 prec = (u32)k_prec[g_gx.bp[0x43] & 7u] << 4;
    if ((ctl >> 15 & 1u) && (ctl >> 16 & 1u)) return prec | (real == 2u || real == 3u ? 7u : 6u); /* IA4, IA8; I4, I8 */
    return prec | k_color[real];
}

static u64 hash(const u8 *p, u32 n)
{
    u64 h = 0xCBF29CE484222325ull, w;
    u32 i;
    for (i = 0; i + 8u <= n; i += 8u) {
        memcpy(&w, p + i, 8);
        h = (h ^ w) * 0x100000001B3ull;
        h ^= h >> 29;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

static void release(ID3D11Texture2D **t, ID3D11ShaderResourceView **s)
{
    if (*s) ID3D11ShaderResourceView_Release(*s);
    if (*t) ID3D11Texture2D_Release(*t);
    *s = NULL, *t = NULL;
}
static void flush(void)
{
    for (u32 i = 0; i < SLOTS; i++) release(&s_tex[i].tex, &s_tex[i].srv);
    memset(s_tex, 0, sizeof s_tex);
    s_count = 0;
    s_flushes++;
}
void gx_tex_invalidate(void) { s_epoch++; }
void gx_tex_new_frame(void) { s_epoch++, s_frame++; }

static int make_usage(ID3D11Texture2D **t, ID3D11ShaderResourceView **s, u32 w, u32 h, const u8 *rgba, int rw)
{
    D3D11_TEXTURE2D_DESC d;
    D3D11_SUBRESOURCE_DATA sd;
    memset(&d, 0, sizeof d);
    d.Width = w, d.Height = h, d.MipLevels = 1, d.ArraySize = 1, d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1, d.Usage = rgba && !rw ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    sd.pSysMem = rgba, sd.SysMemPitch = 4u * w, sd.SysMemSlicePitch = 0;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, rgba ? &sd : NULL, t))) return 0;
    if (FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)*t, NULL, s))) {
        ID3D11Texture2D_Release(*t), *t = NULL;
        return 0;
    }
    return 1;
}
static int make(ID3D11Texture2D **t, ID3D11ShaderResourceView **s, u32 w, u32 h, const u8 *rgba)
{ return make_usage(t, s, w, h, rgba, 0); }

#include "gc_gx_mips.h"

static EfbTex *efb_find(u32 addr)
{
    for (u32 i = 0; i < EFB_SLOTS; i++)
        if (s_efb[i].srv && s_efb[i].addr == addr) return &s_efb[i];
    return NULL;
}

static u64 efb_sig(u32 addr)
{
    const u8 *p = gx_mem(addr, 64);
    return p ? hash(p, 64) : 0;
}

/* The tile rows a copy of w x h writes in its format (BP 0x52 bits 3..6; 4, 8, 16 or 32 bits a texel, in that size's
 * tiles), BP 0x4D's stride apart (in 32-byte lines) */
static void efb_layout(EfbTex *e, u32 ctl, u32 w, u32 h)
{
    static const u8 k_tile_fmt[16] = {0, 1, 1, 3, 3, 3, 6, 1, 1, 1, 1, 3, 3, 1, 1, 1}; /* as I4, I8, IA8 or RGBA8 */
    u32 t = ctl >> 3 & 15u, real = t / 2u + (t & 1u) * 8u, f = k_tile_fmt[real], stride = (g_gx.bp[0x4D] & 0x3FFu) << 5;
    e->half = ctl >> 9 & 1u;
    if (e->half) w = (w + 1u) / 2u, h = (h + 1u) / 2u;
    e->seg = gx_tex_bytes(f, w, 1u), e->n = gx_tex_bytes(f, w, h), e->rows = e->seg ? e->n / e->seg : 0;
    e->row = stride >= e->seg ? stride : e->seg;
}

/* The copy's own bytes in guest memory: its tile rows, each seg bytes, row apart */
static u64 efb_full(const EfbTex *e)
{
    u64 h = 0;
    for (u32 r = 0; r < e->rows; r++) {
        const u8 *p = gx_mem(e->addr + r * e->row, e->seg);
        if (!p) return 0;
        h = h * 0x9E3779B97F4A7C15ull ^ hash(p, e->seg);
    }
    return h;
}

static u32 efb_end(const EfbTex *e) { return e->addr + (e->rows ? (e->rows - 1u) * e->row + e->seg : 64u); }

static void efb_untrack(EfbTex *e)
{
    for (u32 p = e->pg0; p < e->pg1; p++) gc_efb_pages[p] &= ~(1ull << (e - s_efb));
    free(e->dirty);
    e->dirty = NULL, e->pg0 = e->pg1 = 0;
}

/* The copy written into guest memory in its format (gx_efb_encode), in the 32-byte tiles still as they were when it was
 * copied (the game's own writes since are kept), then dropped: memory is the texture from now on */
static void efb_writeback(EfbTex *e, const char *why)
{
    u8 *px = e->dirty && e->tex ? gx_read_pixels(e->tex, 0, 0, e->w, e->h) : NULL, *enc = px ? (u8 *)calloc(e->rows, e->seg) : NULL;
    if (enc) {
        gx_efb_encode(enc, e->seg, e->rows, px, e->w, e->h, e->ctl, e->view);
        for (u32 r = 0; r < e->rows; r++) {
            u8 *m = gc_ram(e->addr + r * e->row, e->seg);
            for (u32 b = 0; m && b + 32u <= e->seg; b += 32u)
                if (!(e->dirty[(r * e->seg + b) >> 8] >> ((r * e->seg + b) >> 5 & 7u) & 1u) || GX_PLANT(6)) memcpy(m + b, enc + r * e->seg + b, 32);
        }
        if (s_efb_written++ < 64u) port_log("gx: EFB copy at %08x (%ux%u) written back to memory in frame %u (%s)%c", e->addr, e->w, e->h, gc_gx_frames(), why, 10);
        gx_tex_invalidate();
    }
    free(px), free(enc);
    efb_untrack(e);
    release(&e->tex, &e->srv);
}

/* Every kept copy (but keep) whose tile rows meet [lo, hi) written back */
static void efb_writeback_range(u32 lo, u32 hi, const EfbTex *keep, const char *why)
{
    for (u32 i = 0; i < EFB_SLOTS; i++)
        if (&s_efb[i] != keep && s_efb[i].srv && s_efb[i].dirty && s_efb[i].addr < hi && lo < efb_end(&s_efb[i])) efb_writeback(&s_efb[i], why);
}

/* Index by page so each store only visits the copies it can overlap. */
static void efb_track(EfbTex *e)
{
    u32 end = efb_end(e);
    efb_untrack(e);
    if (!e->rows || e->seg < 32u || !gc_ram(e->addr, 1) || end - 1u >= GC_MEM1_SIZE) return;
    e->dirty = (u8 *)calloc(((size_t)e->rows * e->seg / 32u + 7u) / 8u, 1);
    if (!e->dirty) return;
    e->pg0 = e->addr >> 12, e->pg1 = ((end - 1u) >> 12) + 1u;
    for (u32 p = e->pg0; p < e->pg1; p++) gc_efb_pages[p] |= 1ull << (e - s_efb);
}

void gx_tex_efb_dirty(u32 a, u32 n)
{
    unsigned long i;
    u64 slots = gc_efb_pages[a >> 12];
    for (u32 p = (a >> 12) + 1u; p < ((a + n + 4095u) >> 12); p++) slots |= gc_efb_pages[p];
    for (; _BitScanForward64(&i, slots); slots &= slots - 1u) {
        EfbTex *e = &s_efb[i];
        if (a + n <= e->addr || efb_end(e) <= a) continue;
        /* Contiguous copies need no row division for a single-tile store. */
        if (n && e->row == e->seg && (a ^ (a + n - 1u)) < 32u) {
            u32 t = (a - e->addr) >> 5;
            e->dirty[t >> 3] |= (u8)(1u << (t & 7u));
            continue;
        }
        for (u32 p = a < e->addr ? e->addr : a; p < a + n; p = (p | 31u) + 1u) {
            u32 r = (p - e->addr) / e->row, b = (p - e->addr) % e->row, t = (r * e->seg + b) >> 5;
            if (r < e->rows && b < e->seg) e->dirty[t >> 3] |= (u8)(1u << (t & 7u));
        }
    }
}

void gx_tex_efb_copy(u32 addr, u32 ctl, void *efb_tex, u32 x, u32 y, u32 w, u32 h)
{
    EfbTex *e = efb_find(addr), probe;
    D3D11_BOX box = {x, y, 0, x + w, y + h, 1};
    if (!w || !h || !g_gfx.dev) return;
    memset(&probe, 0, sizeof probe);
    probe.addr = addr;
    efb_layout(&probe, ctl, w, h); /* what it covers; older copies under it are written first, as they were */
    efb_writeback_range(addr, efb_end(&probe), e && e->n == probe.n && e->row == probe.row ? e : NULL, "a new copy over it");
    if (!e) {
        for (u32 i = 0; i < EFB_SLOTS && !e; i++)
            if (!s_efb[i].srv) e = &s_efb[i];
        if (!e && (e = &s_efb[addr / 32u % EFB_SLOTS])->srv) efb_writeback(e, "evicted"); /* full: one goes */
    }
    if (e->srv && (e->shared || e->w != w || e->h != h)) release(&e->tex, &e->srv);
    e->shared = 0;
    if (!e->srv && !make(&e->tex, &e->srv, w, h, NULL)) return;
    e->addr = addr, e->w = w, e->h = h, e->sig = efb_sig(addr), e->view = copy_view(ctl);
    e->real = (ctl >> 3 & 15u) / 2u + (ctl >> 3 & 1u) * 8u;
    efb_layout(e, ctl, w, h);
    e->ctl = ctl, e->full = efb_full(e), e->checked = s_frame, e->gen++;
    efb_track(e);
    if (gx_trace_on()) port_log("gx: EFB copy %ux%u ctl %06x to %08x in frame %u%c", w, h, ctl, addr, gc_gx_frames(), 10);
    ID3D11DeviceContext_CopySubresourceRegion(g_gfx.ctx, (ID3D11Resource *)e->tex, 0, 0, 0, 0, (ID3D11Resource *)efb_tex, 0, &box);
    if (gx_display_rt) gx_display_copy((u32)(e - s_efb), &box);
    s_efb_made++;
}

static u32 map_reg(u32 map, u32 off) { return g_gx.bp[(map < 4u ? 0x80u + map : 0xA0u + map - 4u) + off]; }

ID3D11ShaderResourceView *gx_tex_bind(u32 map, ID3D11SamplerState **samp, u64 *key)
{
    u32 img0 = map_reg(map, 0x08), addr = (map_reg(map, 0x14) & 0xFFFFFFu) << 5, tl = map_reg(map, 0x18);
    u32 w = (img0 & 0x3FFu) + 1u, h = (img0 >> 10 & 0x3FFu) + 1u, fmt = img0 >> 20 & 15u;
    u32 n = gx_tex_bytes(fmt, w, h), pal = fmt == 8u || fmt == 9u || fmt == 10u, tkey = pal ? tl & 0xFFFu : 0u, slot;
    u32 plen = fmt == 8u ? 32u : fmt == 9u ? 512u : 0x8000u, gen = gx_tlut_gen();
    u32 mode = map_reg(map, 0), lod = map_reg(map, 4), bytes = n;
    u32 levels = mip_chain(fmt, w, h, mode, lod, &bytes);
    const u8 *src = gx_mem(addr, bytes), *tlut = pal ? gx_tmem((tl & 0x3FFu) << 9) : NULL;
    EfbTex *e = efb_find(addr);
    Tex *t;
    u64 hs, hp;
    *samp = base_sampler(mode);
    if (e) {
        int same = e->sig == efb_sig(addr);
        if (same && e->n && e->checked != s_frame) {
            e->checked = s_frame;
            same = e->full == efb_full(e);
        }
        if (same && (e->half || !e->dirty || (w == e->w && h == e->h))) {
            s_efb_used++;
            gx_tex_views |= (e->view & 15u) << (4u * map);
            gx_tex_prec |= (e->view >> 4 & 3u) << (2u * map);
            if (gx_display_rt) gx_display_maps[map] = gx_display_map((u32)(e - s_efb));
            return e->srv;
        }
        s_efb_stale += !same; /* the game wrote over some of it, or reads it at another size: memory holds both */
        efb_writeback(e, same ? "read at another size" : "the game wrote over part of it");
    }
    if (!n) return s_bad_fmt++, NULL;
    if (!src && bytes != n) src = gx_mem(addr, n), levels = 1;
    if (!src) return s_bad_mem++, NULL;
    if (levels > 1) {
        n = bytes;
        tkey |= levels << 16;
        *samp = mip_sampler(mode, lod);
    }
    if (s_count > SLOTS * 3u / 4u) flush();
    slot = (addr >> 5 ^ fmt * 0x9E37u ^ w * 31u ^ h * 131u ^ tkey * 7u) & (SLOTS - 1u);
    for (;; slot = (slot + 1u) & (SLOTS - 1u)) {
        t = &s_tex[slot];
        if (!t->used || (t->addr == addr && t->fmt == fmt && t->w == w && t->h == h && t->tlut == tkey)) break;
    }
    if (t->used && t->checked == s_epoch) {
        if (!pal || t->tgen == gen) goto bound;
        t->tgen = gen;
        if (hash(tlut, plen) * 31u == t->phash) goto bound;
    }
    hp = pal ? hash(tlut, plen) * 31u : 0u;
    hs = hash(src, n) ^ hp;
    if (t->used) {
        t->checked = s_epoch, t->tgen = gen, t->phash = hp;
        if (t->hash == hs) goto bound;
        release(&t->tex, &t->srv);
        s_rehash++;
    } else s_count++;
    if (!s_rgba && (s_rgba = (u8 *)malloc(1024u * 1024u * 4u)) == NULL) return NULL;
    t->used = 1, t->addr = addr, t->fmt = fmt, t->w = w, t->h = h, t->tlut = tkey, t->hash = hs, t->checked = s_epoch;
    t->tgen = gen, t->phash = hp;
    if (levels > 1) {
        if (!upload_mips(t, src, levels, tlut, tl >> 10 & 3u)) return NULL;
        s_decodes++;
        goto bound;
    }
    gx_tex_decode(s_rgba, src, fmt, w, h, tlut, tl >> 10 & 3u);
    /* Compare adjacent decoded texels once per upload, including alpha.
     * Tiled padding, compression and unused palette entries do not matter.
     * EFB copies and mip chains are not known to be uniform. */
    t->solid = !memcmp(s_rgba, s_rgba + 4, 4u * (w * h - 1u));
    s_decodes++;
    if (!make(&t->tex, &t->srv, w, h, s_rgba)) return NULL;
bound:
    if (t->solid && t->srv) gx_tex_solid |= 1u << map;
    if (key && t->srv) *key = t->hash;
    return t->srv;
}
u32 gx_tex_digest(u32 map, char hex[65])
{
    u32 img = map_reg(map, 8), addr = map_reg(map, 0x14) << 5, tl = map_reg(map, 0x18);
    u32 fmt = img >> 20 & 15u, w = (img & 1023u) + 1u, h = (img >> 10 & 1023u) + 1u;
    u32 n = gx_tex_bytes(fmt, w, h), bytes = n;
    EfbTex *e = efb_find(addr);
    u32 levels = e ? 1 : mip_chain(fmt, w, h, map_reg(map, 0), map_reg(map, 4), &bytes);
    const u8 *src = gc_ram(addr, bytes);
    if (!src && levels > 1) src = gc_ram(addr, n), levels = 1;
    else n = bytes;
    u8 *owned = NULL;
    if (e) {
        src = owned = gx_read_pixels(e->tex, 0, 0, e->w, e->h);
        n = e->w * e->h * 4u;
    } else if (src && fmt >= 8u && fmt <= 10u) {
        u32 pal = fmt == 8u ? 32u : fmt == 9u ? 512u : 32768u;
        owned = malloc(n + pal);
        if (owned) {
            memcpy(owned, src, n);
            memcpy(owned + n, gx_tmem((tl & 0x3FFu) << 9), pal);
            src = owned;
            n += pal;
        } else gx_fcap_ok = 0;
    }
    if (!gx_sha256(src ? src : (const u8 *)"", src ? n : 0, hex)) {
        gx_fcap_ok = 0;
        strcpy_s(hex, 65, "0000000000000000000000000000000000000000000000000000000000000000");
    }
    free(owned);
    return levels;
}

void gx_tex_pack_save(void)
{
    for (u32 i = 0; i < EFB_SLOTS; i++) {
        EfbTex *e = &s_efb[i];
        u32 header[] = {e->addr, e->w, e->h, e->view, (u32)e->sig, (u32)(e->sig >> 32), i};
        if (e->tex) gx_pack_surface(GX_PACK_EFB_TEXTURE, e->tex, header, _countof(header));
    }
}

int gx_tex_pack_load(const u8 *data, u32 size)
{
    u32 header[7];
    EfbTex *e;
    if (size < sizeof header) return 0;
    memcpy(header, data, sizeof header);
    if (!header[1] || !header[2] || header[1] > GX_EFB_W || header[2] > GX_EFB_H ||
        size - sizeof header != header[1] * header[2] * 4u || (header[3] & 15u) > 9u || header[3] > 0x3Fu) return 0;
    if (header[6] >= EFB_SLOTS || s_efb[header[6]].tex) return 0;
    e = &s_efb[header[6]];
    s_efb_made++;
    e->addr = header[0], e->w = header[1], e->h = header[2], e->view = header[3];
    e->sig = (u64)header[5] << 32 | header[4], e->n = 0, e->full = 0, e->row = 0, e->rows = 0, e->dirty = NULL, e->pg0 = e->pg1 = 0;
    return make(&e->tex, &e->srv, e->w, e->h, data + sizeof header);
}

void gx_tex_report(void)
{
    port_log("gx textures: %u decoded (%u again after a change), %u kept, %u flushes; %u EFB copies kept, %u draws sampled one, %u found overwritten, %u written back; "
             "%u unknown formats, %u outside memory; %u TLUT loads\n",
             s_decodes, s_rehash, s_count, s_flushes, s_efb_made, s_efb_used, s_efb_stale, s_efb_written, s_bad_fmt, s_bad_mem, gx_tlut_loads());
}

void gc_state_gx_texcache(GcState *s)
{
    GC_FIELD(s_frame); GC_FIELD(s_epoch); GC_FIELD(gc_efb_pages);
}

EfbTex *gx_rewind_textures(int invalidate)
{
    if (invalidate) flush();
    return s_efb;
}
