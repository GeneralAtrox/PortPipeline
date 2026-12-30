/* Cache decoded GX memory textures by address, format, size, mip count and
 * palette bytes (gc_gx_texstore.c). Recheck the image each frame and after a
 * BP 0x66 invalidation: its bytes are hashed again only if one of its pages
 * was written since (gc_mem_pages.c). A TLUT load that changes TMEM has the
 * palettes hashed again.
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
#include "gc_gx_texstore.h"

#ifdef GC_REPLAY_TESTS
#define GX_PLANT(n) (gx_replay_plant == (n)) /* plant 6: a copy written back over the game's own tiles */
#else
#define GX_PLANT(n) 0
#endif
#include "gc_rewind_gpu.h"
static EfbTex s_efb[EFB_SLOTS];
u64 gc_efb_pages[GC_MEM1_SIZE >> 12];
static u32 s_frame = 1, s_efb_stale, s_efb_written;
static u32 s_epoch = 1, s_decodes, s_rehash, s_unchanged, s_bad_fmt, s_bad_mem, s_efb_used, s_efb_made, s_flushes;
static struct { u32 gen; u64 hash; } s_pal[3][1024]; /* C4, C8, C14X2 at each TMEM place, as of that gx_tlut_gen */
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

/* GC_PAGE_CHECK=1: bytes whose stamp did not move must still hash as they did */
static void check_unchanged(int same, u32 addr)
{
    if (!same) gc_stop("page_check", "guest memory changed without its page being marked (gc_mem_pages.c)", addr);
}

static u64 palette_hash(u32 fmt, u32 tl)
{
    static const u32 k_bytes[3] = {32u, 512u, 0x8000u};
    u32 at = tl & 0x3FFu, gen = gx_tlut_gen();
    if (s_pal[fmt - 8u][at].gen != gen) {
        s_pal[fmt - 8u][at].hash = gx_tex_hash(gx_tmem(at << 9), k_bytes[fmt - 8u]) * 31u;
        s_pal[fmt - 8u][at].gen = gen;
    }
    return s_pal[fmt - 8u][at].hash;
}

void gx_tex_invalidate(void) { s_epoch++; }
void gx_tex_new_frame(void) { s_epoch++, s_frame++; }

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
    return p ? gx_tex_hash(p, 64) : 0;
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
        h = h * 0x9E3779B97F4A7C15ull ^ gx_tex_hash(p, e->seg);
    }
    return h;
}

static u32 efb_end(const EfbTex *e) { return e->addr + (e->rows ? (e->rows - 1u) * e->row + e->seg : 64u); }

/* efb_full again, or full itself while no page of the footprint was written; a recording needs the read */
static u64 efb_full_now(EfbTex *e)
{
    u64 stamp = gc_pages_stamp(e->addr, efb_end(e) - e->addr);
    if (stamp == e->stamp && !gx_recording()) {
        if (gc_pages_check()) check_unchanged(efb_full(e) == e->full, e->addr);
        return e->full;
    }
    e->stamp = stamp;
    return efb_full(e);
}

static void efb_untrack(EfbTex *e)
{
    for (u32 p = e->pg0; p < e->pg1; p++) gc_efb_pages[p] &= ~(1ull << (e - s_efb));
    gc_pages_trace(e->pg0, e->pg1);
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
    gx_surface_give(&e->tex, &e->srv);
    e->stamp = 0; /* full is the copy's, not what memory holds now */
}

/* Every kept copy (but keep) whose tile rows meet [lo, hi) written back */
static void efb_writeback_range(u32 lo, u32 hi, const EfbTex *keep, const char *why)
{
    for (u32 i = 0; i < EFB_SLOTS; i++)
        if (&s_efb[i] != keep && s_efb[i].srv && s_efb[i].dirty && s_efb[i].addr < hi && lo < efb_end(&s_efb[i])) efb_writeback(&s_efb[i], why);
}

u32 gc_efb_gen = 1;
GcDirtyGroup gc_efb_marked[GC_MEM1_SIZE >> 10];

static void reset_marks(void)
{
    if (!++gc_efb_gen) {
        memset(gc_efb_marked, 0, sizeof gc_efb_marked);
        gc_efb_gen = 1;
    }
}

/* Index by page so each store only visits the copies it can overlap. */
static void efb_track(EfbTex *e)
{
    u32 end = efb_end(e);
    reset_marks();
    efb_untrack(e);
    if (!e->rows || e->seg < 32u || !gc_ram_read(e->addr, 1) || end - 1u >= GC_MEM1_SIZE) return;
    e->dirty = (u8 *)calloc(((size_t)e->rows * e->seg / 32u + 7u) / 8u, 1);
    if (!e->dirty) return;
    e->pg0 = e->addr >> 12, e->pg1 = ((end - 1u) >> 12) + 1u;
    for (u32 p = e->pg0; p < e->pg1; p++) gc_efb_pages[p] |= 1ull << (e - s_efb);
    gc_pages_trace(e->pg0, e->pg1);
}

void gx_tex_efb_dirty(u32 a, u32 n)
{
    unsigned long i;
    if (!n) return;
    /* A store claims a whole 32-byte tile for every overlapping copy. Only
     * repeat stores to that same tile can skip the scan until the next copy. */
    int single = (a ^ (a + n - 1u)) < 32u;
    if (single) {
        GcDirtyGroup *g = &gc_efb_marked[a >> 10];
        u32 mask = 1u << ((a >> 5) & 31u);
        if (g->gen != gc_efb_gen) g->gen = gc_efb_gen, g->tiles = 0;
        else if (g->tiles & mask) return;
        g->tiles |= mask;
    }
    u64 slots = gc_efb_pages[a >> 12];
    for (u32 p = (a >> 12) + 1u; p < ((a + n + 4095u) >> 12); p++) slots |= gc_efb_pages[p];
    for (; _BitScanForward64(&i, slots); slots &= slots - 1u) {
        EfbTex *e = &s_efb[i];
        if (a + n <= e->addr || efb_end(e) <= a) continue;
        /* Contiguous copies need no row division for a single-tile store. */
        if (single && e->row == e->seg) {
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
    gx_submit_sync(); /* finish draws to the source and reads of the previous copy */
    memset(&probe, 0, sizeof probe);
    probe.addr = addr;
    efb_layout(&probe, ctl, w, h); /* what it covers; older copies under it are written first, as they were */
    efb_writeback_range(addr, efb_end(&probe), e && e->n == probe.n && e->row == probe.row ? e : NULL, "a new copy over it");
    if (!e) {
        for (u32 i = 0; i < EFB_SLOTS && !e; i++)
            if (!s_efb[i].srv) e = &s_efb[i];
        if (!e && (e = &s_efb[addr / 32u % EFB_SLOTS])->srv) efb_writeback(e, "evicted"); /* full: one goes */
    }
    if (e->srv && (e->shared || e->w != w || e->h != h || gx_surface_held(e->srv))) gx_surface_give(&e->tex, &e->srv);
    e->shared = 0;
    if (!e->srv && !gx_surface_take(w, h, 1, &e->tex, &e->srv)) return;
    if (e->addr != addr || e->n != probe.n || e->seg != probe.seg || e->row != probe.row) e->stamp = 0; /* another footprint */
    e->addr = addr, e->w = w, e->h = h, e->sig = efb_sig(addr), e->view = copy_view(ctl);
    e->real = (ctl >> 3 & 15u) / 2u + (ctl >> 3 & 1u) * 8u;
    efb_layout(e, ctl, w, h);
    e->ctl = ctl, e->full = efb_full_now(e), e->checked = s_frame, e->gen++;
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
    u32 n, pal = fmt == 8u || fmt == 9u || fmt == 10u;
    u32 mode = map_reg(map, 0), lod = map_reg(map, 4), bytes;
    u32 levels = mip_layout(img0, mode, lod, &n, &bytes);
    const u8 *src = gx_mem(addr, bytes), *tlut = pal ? gx_tmem((tl & 0x3FFu) << 9) : NULL;
    EfbTex *e = efb_find(addr);
    Tex *t;
    GxTexKey k;
    u64 stamp;
    *samp = base_sampler(mode);
    if (e) {
        int same = e->sig == efb_sig(addr);
        if (same && e->n && e->checked != s_frame) {
            e->checked = s_frame;
            same = e->full == efb_full_now(e);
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
        *samp = mip_sampler(mode, lod);
    }
    k.addr = addr, k.fmt = fmt, k.w = w, k.h = h, k.levels = levels;
    k.tlut = pal ? tl >> 10 & 3u : 0u, k.phash = pal ? palette_hash(fmt, tl) : 0u;
    t = gx_store_get(&k, s_frame);
    if (t->srv && t->checked == s_epoch) goto bound;
    t->checked = s_epoch;
    stamp = gc_pages_stamp((u32)(src - gc_mem1), n); /* before the hash */
    if (t->srv && t->stamp == stamp) {
        if (gc_pages_check()) check_unchanged((gx_tex_hash(src, n) ^ k.phash) == t->hash, addr);
        s_unchanged++;
        goto bound;
    }
    u64 hs = gx_tex_hash(src, n) ^ k.phash;
    t->stamp = stamp;
    if (t->srv) {
        if (t->hash == hs) goto bound;
        s_rehash++;
    }
    t->hash = hs;
    if (!s_rgba && (s_rgba = (u8 *)malloc(1024u * 1024u * 4u)) == NULL) gc_stop("host_memory", "no memory to decode textures in", 0);
    if (!gx_store_surface(t)) return NULL;
    upload(t, src, tlut);
    s_decodes++;
bound:
    if (t->solid) gx_tex_solid |= 1u << map;
    if (key) *key = t->hash;
    return t->srv;
}

u32 gx_tex_digest(u32 map, char hex[65])
{
    u32 img = map_reg(map, 8), addr = map_reg(map, 0x14) << 5, tl = map_reg(map, 0x18);
    u32 fmt = img >> 20 & 15u, w = (img & 1023u) + 1u, h = (img >> 10 & 1023u) + 1u;
    u32 n = gx_tex_bytes(fmt, w, h), bytes = n;
    EfbTex *e = efb_find(addr);
    u32 levels = e ? 1 : mip_chain(fmt, w, h, map_reg(map, 0), map_reg(map, 4), &bytes);
    const u8 *src = gc_ram_read(addr, bytes);
    if (!src && levels > 1) src = gc_ram_read(addr, n), levels = 1;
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
    if (!gx_surface_take(e->w, e->h, 1, &e->tex, &e->srv)) return 0;
    ID3D11DeviceContext_UpdateSubresource(g_gfx.ctx, (ID3D11Resource *)e->tex, 0, NULL, data + sizeof header, e->w * 4u, 0);
    return 1;
}

void gx_tex_report(void)
{
    port_log("gx textures: %u decoded (%u again after a change), %u kept, %u flushes; %u EFB copies kept, %u draws sampled one, %u found overwritten, %u written back; "
             "%u unknown formats, %u outside memory; %u TLUT loads\n",
             s_decodes, s_rehash, gx_store_count(), s_flushes, s_efb_made, s_efb_used, s_efb_stale, s_efb_written, s_bad_fmt, s_bad_mem, gx_tlut_loads());
    port_log("gx textures: %u checks skipped, their pages not written since\n", s_unchanged);
    gx_store_report();
}

void gc_state_gx_texcache(GcState *s)
{
    if (s->load) reset_marks();
    GC_FIELD(s_frame); GC_FIELD(s_epoch); GC_FIELD(gc_efb_pages);
    if (s->load) gc_pages_trace(0, GC_PAGES);
    memset(s_pal, 0, sizeof s_pal); /* a restored TMEM can have an older generation's number */
}

EfbTex *gx_rewind_textures(int invalidate)
{
    if (invalidate) reset_marks(), gx_store_clear(), s_flushes++;
    return s_efb;
}
