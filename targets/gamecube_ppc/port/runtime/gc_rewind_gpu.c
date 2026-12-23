/* Snapshot render targets on the GPU. No staging, readback or guest writeback.
 * Their surfaces come from a pool sized for the whole rewind window, so a
 * capture in steady play is five copies and creates nothing.
 * Retain EFB-copy SRVs until the slot expires. The next copy to a shared
 * slot allocates a fresh resource, including the optional display mirror. */
#include <stdlib.h>
#include "gc_rewind_internal.h"
#include "gc_rewind_gpu.h"
#include "gc_gx_texstore.h"

enum { COLOR, DEPTH, FRAME, DISPLAY, DISPLAY_Z, SURFACES };
struct GcGpu {
    ID3D11Texture2D *rt[SURFACES];
    EfbTex efb[EFB_SLOTS];
    DisplayCopy mirror[EFB_SLOTS];
};

/* The surfaces of each kind no snapshot holds, all of one description (the
 * live surface's when last asked). Any other is released when given back:
 * the window or the display options changed. */
#define POOL 640u
static struct Pool {
    D3D11_TEXTURE2D_DESC d;
    u32 made, n; /* made: of this description, in snapshots or here */
    ID3D11Texture2D *spare[POOL];
} s_pool[SURFACES];
static u32 s_reserve;

/* One spare fewer. The COM macros evaluate their argument twice, so no --n inside one */
static void pool_free(struct Pool *q)
{
    ID3D11Texture2D *t = q->spare[--q->n];
    ID3D11Texture2D_Release(t);
}

static struct Pool *pool_for(int kind, ID3D11Texture2D *live)
{
    struct Pool *q = &s_pool[kind];
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(live, &d);
    d.MiscFlags = 0;
    if (memcmp(&d, &q->d, sizeof d)) {
        while (q->n) pool_free(q);
        q->d = d, q->made = 0;
    }
    return q;
}

static ID3D11Texture2D *pool_make(struct Pool *q)
{
    ID3D11Texture2D *t = NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &q->d, NULL, &t))) return NULL;
    q->made++;
    return t;
}

static void pool_give(int kind, ID3D11Texture2D *t)
{
    struct Pool *q = &s_pool[kind];
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(t, &d);
    if (!memcmp(&d, &q->d, sizeof d)) {
        if (s_reserve && q->n < POOL) {
            q->spare[q->n++] = t;
            return;
        }
        if (q->made) q->made--;
    }
    ID3D11Texture2D_Release(t);
}

/* The surfaces a snapshot copies; the caller releases DISPLAY_Z's reference */
static DisplayCopy *live_surfaces(ID3D11Texture2D *live[SURFACES])
{
    live[COLOR] = g_gxd.efb, live[DEPTH] = g_gxd.depth, live[FRAME] = g_gfx.frame, live[DISPLAY] = live[DISPLAY_Z] = NULL;
    DisplayCopy *m = gx_rewind_display(&live[DISPLAY], 0);
    if (gx_display_depth)
        ID3D11DepthStencilView_GetResource(gx_display_depth, (ID3D11Resource **)&live[DISPLAY_Z]);
    return m;
}

void gc_gpu_reserve(u32 points, int ahead)
{
    ID3D11Texture2D *live[SURFACES];
    s_reserve = points;
    if (!points) {
        for (int i = 0; i < SURFACES; i++)
            for (struct Pool *q = &s_pool[i]; q->n; q->made--) pool_free(q);
        return;
    }
    if (!g_gxd.ready || !ahead) return;
    live_surfaces(live);
    for (int i = 0; i < SURFACES; i++) {
        if (!live[i]) continue;
        struct Pool *q = pool_for(i, live[i]);
        if (q->made < points && q->n < POOL) {
            ID3D11Texture2D *t = pool_make(q);
            if (t) q->spare[q->n++] = t;
            break; /* one a tick: the window fills over its first seconds, not in one frame */
        }
        if (q->made > points + 2u && q->n) {
            pool_free(q);
            q->made--;
            break;
        }
    }
    if (live[DISPLAY_Z]) ID3D11Texture2D_Release(live[DISPLAY_Z]);
}

/* Include native render targets and the EFB copies kept alive by references.
 * Charge shared textures conservatively to each slot that pins them. */
static u64 texture_bytes(ID3D11Texture2D *tex)
{
    if (!tex) return 0;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(tex, &d);
    return (u64)d.Width * d.Height * d.ArraySize * d.SampleDesc.Count * 4;
}

u64 gc_gpu_bytes(const GcGpu *p)
{
    u64 bytes = sizeof *p;
    for (int i = 0; i < SURFACES; ++i) bytes += texture_bytes(p->rt[i]);
    for (u32 i = 0; i < EFB_SLOTS; ++i) {
        const EfbTex *e = &p->efb[i];
        bytes += texture_bytes(e->tex) + texture_bytes(p->mirror[i].tex);
        if (e->dirty) bytes += ((u64)e->rows * e->seg / 32 + 7) / 8;
    }
    return bytes;
}

/* Called from the paused settings overlay before the ring has any
 * samples. Measure live descriptors without allocating a snapshot. */
u64 gc_gpu_estimate(void)
{
    ID3D11Texture2D *display = NULL;
    DisplayCopy *m = gx_rewind_display(&display, 0);
    EfbTex *e = gx_rewind_textures(0);
    u64 bytes = texture_bytes(g_gxd.efb) + texture_bytes(g_gxd.depth) +
                texture_bytes(g_gfx.frame) + 2 * texture_bytes(display);
    for (u32 i = 0; i < EFB_SLOTS; ++i)
        bytes += texture_bytes(e[i].tex) + texture_bytes(m[i].tex);
    return bytes;
}

static void drop_copies(EfbTex *e, DisplayCopy *m)
{
    for (u32 i = 0; i < EFB_SLOTS; i++) {
        gx_surface_give(&e[i].tex, &e[i].srv);
        free(e[i].dirty);
        gx_surface_give(&m[i].tex, &m[i].view);
    }
}

void gc_gpu_release(GcGpu *p)
{
    if (!p) return;
    for (int i = 0; i < SURFACES; i++)
        if (p->rt[i]) pool_give(i, p->rt[i]);
    drop_copies(p->efb, p->mirror);
    free(p);
}

/* Prepare every allocation before touching the live tables on load. */
static int retain(GcGpu *p, EfbTex *e, DisplayCopy *m)
{
    for (u32 i = 0; i < EFB_SLOTS; i++) {
        u8 *bits = NULL;
        if (e[i].dirty) {
            size_t n = ((size_t)e[i].rows * e[i].seg / 32 + 7) / 8;
            if (!(bits = malloc(n))) return 0;
            memcpy(bits, e[i].dirty, n);
        }
        if (e[i].tex) ID3D11Texture2D_AddRef(e[i].tex);
        if (e[i].srv) ID3D11ShaderResourceView_AddRef(e[i].srv);
        if (m[i].tex) ID3D11Texture2D_AddRef(m[i].tex);
        if (m[i].view) ID3D11ShaderResourceView_AddRef(m[i].view);
        e[i].shared = m[i].shared = 1;
        p->efb[i] = e[i];
        p->efb[i].dirty = bits;
        p->mirror[i] = m[i];
    }
    return 1;
}

static int compatible(ID3D11Texture2D *a, ID3D11Texture2D *b)
{
    D3D11_TEXTURE2D_DESC x, y;
    if (!a || !b) return a == b;
    ID3D11Texture2D_GetDesc(a, &x);
    ID3D11Texture2D_GetDesc(b, &y);
    return x.Width == y.Width && x.Height == y.Height && x.Format == y.Format &&
           x.MipLevels == y.MipLevels && x.ArraySize == y.ArraySize &&
           x.SampleDesc.Count == y.SampleDesc.Count && x.SampleDesc.Quality == y.SampleDesc.Quality;
}

static int transfer(GcGpu *p, int load)
{
    ID3D11Texture2D *live[SURFACES];
    GcGpu tmp = {0};
    EfbTex *e = gx_rewind_textures(0);
    DisplayCopy *m = live_surfaces(live);
    int ok = 0;
    for (int i = 0; i < SURFACES; i++) {
        if (load) {
            /* The boot checkpoint has no visible picture. The window
             * can have resized between device creation and first XFB. */
            if (load == 2 && i >= FRAME) continue;
            if (!compatible(live[i], p->rt[i])) goto done; /* window or MSAA changed */
        } else if (live[i]) {
            struct Pool *q = pool_for(i, live[i]);
            p->rt[i] = q->n ? q->spare[--q->n] : pool_make(q);
            if (!p->rt[i]) goto done;
        }
    }
    if (load) {
        if (!retain(&tmp, p->efb, p->mirror)) {
            drop_copies(tmp.efb, tmp.mirror);
            goto done;
        }
        gx_submit_invalidate();
        if (g_gfx.ctx) ID3D11DeviceContext_ClearState(g_gfx.ctx);
        gx_rewind_textures(1);
        gx_rewind_display(&live[DISPLAY], 1);
        drop_copies(e, m);
        memcpy(e, tmp.efb, sizeof tmp.efb);
        memcpy(m, tmp.mirror, sizeof tmp.mirror);
    } else if (!retain(p, e, m)) goto done;
    for (int i = 0; i < SURFACES; i++) {
        if (!live[i] || (load == 2 && i >= FRAME)) continue;
        ID3D11DeviceContext_CopyResource(g_gfx.ctx, (ID3D11Resource *)(load ? live[i] : p->rt[i]),
                                        (ID3D11Resource *)(load ? p->rt[i] : live[i]));
    }
    ok = 1;
done:
    if (live[DISPLAY_Z]) ID3D11Texture2D_Release(live[DISPLAY_Z]);
    return ok;
}

int gc_gpu_capture(GcGpu **out)
{
    *out = calloc(1, sizeof **out);
    if (!*out) return 0;
    gfx_lock();
    gx_submit_sync();
    int ok = transfer(*out, 0);
    gfx_unlock();
    return ok;
}

int gc_gpu_restore(GcGpu *gpu, int boot)
{
    gfx_lock();
    int ok = transfer(gpu, boot ? 2 : 1);
    gfx_unlock();
    return ok;
}
