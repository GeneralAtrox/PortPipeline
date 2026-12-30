/* A buffered SDK can submit a static picture again after uploading unrelated surfaces over both layers. The renderer
 * keeps the completed picture only on an exact repeat with incompatible subviews in both lists; normal same-layout
 * updates draw. pvr_scanout_same (pvr_draw.c, render) decides it for the scene just parsed.
 *
 * Deciding costs little: the texture keys are looked for before any vertex (a miss changes nothing), a differing
 * vertex array is found by a few probes spread over it, and the exact compare a repeat needs reads 64 bytes at a time.
 * No digest stands in for that compare, so a changed scene is never kept. */
#include <stddef.h>
#include <string.h>
#include <emmintrin.h>
#include "pvr_int.h"

static u32 g_opaque_key, g_overlay_key;

#define LOAD(p) _mm_loadu_si128((const __m128i *)(p))
#define ALL_EQUAL(x) (_mm_movemask_epi8(x) == 0xffff)

/* Exactly memcmp(pa, pb, n) == 0. */
int pvr_same_bytes(const void *pa, const void *pb, size_t n)
{
    const u8 *a = pa, *b = pb;
    size_t i = 0;
    if (n >= 1024u) /* a scene that moved differs all over: seven looks inside it find most */
        for (size_t k = 1; k < 8u; k++) {
            size_t at = (n >> 3) * k;
            if (!ALL_EQUAL(_mm_cmpeq_epi8(LOAD(a + at), LOAD(b + at)))) return 0;
        }
    for (; n - i >= 64u; i += 64u) {
        __m128i x = _mm_and_si128(_mm_cmpeq_epi8(LOAD(a + i), LOAD(b + i)), _mm_cmpeq_epi8(LOAD(a + i + 16), LOAD(b + i + 16)));
        __m128i y = _mm_and_si128(_mm_cmpeq_epi8(LOAD(a + i + 32), LOAD(b + i + 32)),
                                  _mm_cmpeq_epi8(LOAD(a + i + 48), LOAD(b + i + 48)));
        if (!ALL_EQUAL(_mm_and_si128(x, y))) return 0;
    }
    return !memcmp(a + i, b + i, n - i);
}

/* Are count vertices the same in the bits the two masks keep of each vertex's halves? */
static int same_vertices(const PvrVtx *v, const PvrVtx *w, u32 count, __m128i first, __m128i second)
{
    for (u32 k = 0; k < count; k++) {
        const u8 *a = (const u8 *)(v + k), *b = (const u8 *)(w + k);
        __m128i x = _mm_and_si128(_mm_xor_si128(LOAD(a), LOAD(b)), first);
        __m128i y = _mm_and_si128(_mm_xor_si128(LOAD(a + 16), LOAD(b + 16)), second);
        if (!ALL_EQUAL(_mm_cmpeq_epi8(_mm_or_si128(x, y), _mm_setzero_si128()))) return 0;
    }
    return 1;
}

static int overwritten(const PvrBatch *b, const PvrLateUpload *u, u32 n)
{
    u32 at = (b->tcw & 0x1fffffu) << 3;
    if (!(b->flags & PVR_BF_TEXTURE)) return 0;
    for (u32 i = 0; i < n; i++) {
        if (at - u[i].at >= u[i].bytes || !((b->tcw ^ u[i].format) & 0x38000000u)) continue;
        u32 w = 8u << ((b->tsp >> 3) & 7u), h = 8u << (b->tsp & 7u);
        u32 size = pvr_texture_bytes(b->tcw, w, h, g_pvr.stride);
        if (size && size < u[i].bytes && size <= u[i].bytes - (at - u[i].at)) return 1;
    }
    return 0;
}

static int same_overlay(const PvrScene *a, const PvrScene *b)
{
    const u32 *x = a->range[0][PVRX_LIST_TRANSLUCENT], *y = b->range[0][PVRX_LIST_TRANSLUCENT];
    const __m128i all = _mm_set1_epi32(-1), no_batch = _mm_set_epi32(0, -1, -1, -1); /* PvrVtx.batch is the last word */
    if (x[1] - x[0] != y[1] - y[0]) return 0;
    for (u32 i = 0; i < x[1] - x[0]; i++) {
        PvrBatch p = a->batch[x[0] + i], q = b->batch[y[0] + i];
        const PvrVtx *v = a->vtx + p.first, *w = b->vtx + q.first;
        p.first = q.first;
        if (memcmp(&p, &q, sizeof p) || !same_vertices(v, w, p.count, all, no_batch)) return 0;
    }
    return 1;
}

/* A textured opaque and a textured translucent batch, each overwritten by an upload (n) or still the ones kept. */
static int both_layers(const PvrScene *s, const PvrLateUpload *uploads, u32 n)
{
    int op = 0, tr = 0;
    for (u32 i = 0; i < s->nbatch; i++) {
        const PvrBatch *b = &s->batch[i];
        if (!(b->flags & PVR_BF_TEXTURE) || (n && !overwritten(b, uploads, n))) continue;
        if (!op && b->list == PVRX_LIST_OPAQUE && (n || b->tcw == g_opaque_key))
            op = 1, g_opaque_key = b->tcw;
        if (b->list == PVRX_LIST_TRANSLUCENT && (n || b->tcw == g_overlay_key))
            tr = 1, g_overlay_key = b->tcw;
        if (op && tr) return 1;
    }
    return 0;
}

/* Does s, parsed over late uploads (or none, n = 0, after a kept picture), repeat the scene drawn last? */
int pvr_scanout_same(const PvrScene *s, const PvrScene *drawn, const PvrLateUpload *uploads, u32 n)
{
    const __m128i place = _mm_set_epi32(0, -1, -1, -1); /* x, y, z */
    u32 end;
    if (drawn->passes != 1u || s->passes != 1u) return 0;
    if (n)
        return s->nvtx && s->nbatch && s->nbatch == drawn->nbatch && s->nvtx == drawn->nvtx &&
               pvr_same_bytes(s->batch, drawn->batch, s->nbatch * sizeof *s->batch) &&
               pvr_same_bytes(s->vtx, drawn->vtx, s->nvtx * sizeof *s->vtx) && both_layers(s, uploads, n);
    /* The background can lose duplicate tiles as the old surface table is recycled. Release on new geometry, even if a
     * HUD texture survived. */
    end = s->range[0][PVRX_LIST_OPAQUE][1];
    if (!end || end > drawn->range[0][PVRX_LIST_OPAQUE][1] || !both_layers(s, uploads, 0u) || !same_overlay(s, drawn)) return 0;
    for (u32 i = 0; i < end; i++) {
        const PvrBatch *a = &s->batch[i], *b = &drawn->batch[i];
        if (a->count != b->count || !same_vertices(s->vtx + a->first, drawn->vtx + b->first, a->count, place, _mm_setzero_si128()))
            return 0;
    }
    return 1;
}
