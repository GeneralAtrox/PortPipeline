/* The table of decoded textures: a hash table with a least-recently-drawn list through it, so a full table gives up the
 * texture that has gone longest without a draw, never the whole scene's. Surfaces are default-usage and pooled by size:
 * a texture whose bytes change each frame is uploaded into the surface it has, and one that leaves hands its surface
 * to the next of that size, so steady play creates none.
 *
 * Nearest existing: port/pvr's texture cache (the Dreamcast's, keyed by its texture words and freed by VRAM page). */
#include <windows.h>
#include <string.h>
#include "gc_gx_texstore.h"
#include "base.h"
#include "play_hitch.h"

#define SLOTS 8192u
#define BUCKETS 4096u
#define NONE 0xFFFFu
#define BUDGET (512ull << 20) /* decoded bytes; what this frame draws is kept even above it */
#define POOL 96u
#define POOL_BUDGET (64ull << 20)

typedef struct Surface {
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
    u32 w, h, levels, age;
} Surface;

static Tex s_tex[SLOTS];
static u16 s_bucket[BUCKETS], s_free, s_oldest, s_newest;
static u32 s_used, s_evicted, s_clears, s_made, s_reused, s_pooled, s_age;
static u64 s_bytes, s_pool_bytes;
static int s_ready;
static Surface s_pool[POOL];

u64 gx_tex_hash(const u8 *p, u32 n)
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

static u64 surface_bytes(u32 w, u32 h, u32 levels) { return (u64)w * h * (levels > 1u ? 16u : 12u) / 3u; }

/* Only the caller's reference is left: no checkpoint or kept scene still shows it */
static int sole(ID3D11ShaderResourceView *srv)
{
    ID3D11ShaderResourceView_AddRef(srv);
    return ID3D11ShaderResourceView_Release(srv) == 1u;
}

int gx_surface_held(ID3D11ShaderResourceView *srv) { return srv && !sole(srv); }

static void pool_drop(Surface *s)
{
    s_pool_bytes -= surface_bytes(s->w, s->h, s->levels);
    s_pooled--;
    ID3D11ShaderResourceView_Release(s->srv);
    ID3D11Texture2D_Release(s->tex);
    memset(s, 0, sizeof *s);
}

void gx_surface_give(ID3D11Texture2D **tex, ID3D11ShaderResourceView **srv)
{
    D3D11_TEXTURE2D_DESC d;
    Surface *slot = NULL;
    if (!*tex || !*srv || !sole(*srv)) {
        if (*srv) ID3D11ShaderResourceView_Release(*srv);
        if (*tex) ID3D11Texture2D_Release(*tex);
        *srv = NULL, *tex = NULL;
        return;
    }
    ID3D11Texture2D_GetDesc(*tex, &d);
    u64 bytes = surface_bytes(d.Width, d.Height, d.MipLevels);
    for (;;) {
        Surface *old = NULL;
        slot = NULL;
        for (u32 i = 0; i < POOL; i++) {
            if (!s_pool[i].tex) slot = slot ? slot : &s_pool[i];
            else if (!old || (s32)(s_pool[i].age - old->age) < 0) old = &s_pool[i];
        }
        if ((slot && s_pool_bytes + bytes <= POOL_BUDGET) || !old) break;
        pool_drop(old);
    }
    slot->tex = *tex, slot->srv = *srv, slot->w = d.Width, slot->h = d.Height, slot->levels = d.MipLevels, slot->age = ++s_age;
    s_pool_bytes += bytes;
    s_pooled++;
    *srv = NULL, *tex = NULL;
}

u32 gx_surfaces_made(void) { return (u32)s_made; }

int gx_surface_take(u32 w, u32 h, u32 levels, ID3D11Texture2D **tex, ID3D11ShaderResourceView **srv)
{
    D3D11_TEXTURE2D_DESC d = {0};
    for (u32 i = 0; i < POOL; i++) {
        Surface *s = &s_pool[i];
        if (!s->tex || s->w != w || s->h != h || s->levels != levels) continue;
        gx_submit_flush(); /* a batched draw may still sample what it held */
        *tex = s->tex, *srv = s->srv;
        s_pool_bytes -= surface_bytes(w, h, levels);
        s_pooled--;
        memset(s, 0, sizeof *s);
        s_reused++;
        return 1;
    }
    d.Width = w, d.Height = h, d.MipLevels = levels, d.ArraySize = 1, d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1, d.Usage = D3D11_USAGE_DEFAULT, d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    *srv = NULL;
    u64 hitch = hitch_begin();
    HRESULT made = ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, tex);
    HRESULT seen = FAILED(made) ? made : ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)*tex, NULL, srv);
    hitch_end(HT_TEX_UPLOAD, hitch);
    if (FAILED(made)) return *tex = NULL, 0;
    if (FAILED(seen)) {
        ID3D11Texture2D_Release(*tex);
        *tex = NULL, *srv = NULL;
        return 0;
    }
    s_made++;
    return 1;
}

int gx_store_surface(Tex *t)
{
    if (t->srv && sole(t->srv)) {
        gx_submit_flush();
        return 1;
    }
    gx_surface_give(&t->tex, &t->srv);
    return gx_surface_take(t->k.w, t->k.h, t->k.levels, &t->tex, &t->srv);
}

static u32 bucket(const GxTexKey *k)
{
    u32 h = k->addr >> 5 ^ k->fmt * 0x9E37u ^ k->w * 31u ^ k->h * 131u ^ k->tlut * 7u ^ k->levels << 9 ^ (u32)(k->phash ^ k->phash >> 32);
    return (h * 2654435761u) >> 20; /* 12 bits: BUCKETS */
}

static void lru_unlink(u32 i)
{
    Tex *t = &s_tex[i];
    if (t->older != NONE) s_tex[t->older].newer = t->newer;
    else s_oldest = t->newer;
    if (t->newer != NONE) s_tex[t->newer].older = t->older;
    else s_newest = t->older;
}

static void lru_push(u32 i)
{
    s_tex[i].newer = NONE, s_tex[i].older = s_newest;
    if (s_newest != NONE) s_tex[s_newest].newer = (u16)i;
    else s_oldest = (u16)i;
    s_newest = (u16)i;
}

static void drop(u32 i)
{
    Tex *t = &s_tex[i];
    u16 *link = &s_bucket[bucket(&t->k)];
    while (*link != i) link = &s_tex[*link].next;
    *link = t->next;
    lru_unlink(i);
    gx_surface_give(&t->tex, &t->srv);
    s_bytes -= t->bytes;
    s_used--;
    memset(t, 0, sizeof *t);
    t->next = s_free;
    s_free = (u16)i;
}

static void init(void)
{
    s_ready = 1;
    for (u32 i = 0; i < BUCKETS; i++) s_bucket[i] = NONE;
    for (u32 i = 0; i < SLOTS; i++) s_tex[i].next = (u16)(i + 1u < SLOTS ? i + 1u : NONE);
    s_free = 0;
    s_oldest = s_newest = NONE;
}

Tex *gx_store_get(const GxTexKey *key, u32 frame)
{
    u32 b = bucket(key), i, bytes = (u32)surface_bytes(key->w, key->h, key->levels);
    Tex *t;
    if (!s_ready) init();
    for (i = s_bucket[b]; i != NONE; i = s_tex[i].next)
        if (!memcmp(&s_tex[i].k, key, sizeof *key)) {
            if (i != s_newest) lru_unlink(i), lru_push(i);
            s_tex[i].frame = frame;
            return &s_tex[i];
        }
    while (s_oldest != NONE && (s_free == NONE || (s_bytes + bytes > BUDGET && s_tex[s_oldest].frame != frame))) {
        drop(s_oldest);
        s_evicted++;
    }
    i = s_free;
    t = &s_tex[i];
    s_free = t->next;
    t->k = *key, t->frame = frame, t->bytes = bytes;
    t->next = s_bucket[b];
    s_bucket[b] = (u16)i;
    lru_push(i);
    s_bytes += bytes;
    s_used++;
    return t;
}

void gx_store_clear(void)
{
    if (!s_ready) return;
    while (s_oldest != NONE) drop(s_oldest);
    s_clears++;
}

u32 gx_store_count(void) { return s_used; }

void gx_store_report(void)
{
    port_log("gx texture store: %u of %u entries, %llu MB; %u evicted, %u clears; %u surfaces made, %u reused, %u pooled\n", s_used, SLOTS,
             (unsigned long long)(s_bytes >> 20), s_evicted, s_clears, s_made, s_reused, s_pooled);
}
