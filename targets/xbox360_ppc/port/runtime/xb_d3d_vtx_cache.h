/* Converted vertices kept by what they were made from, so a mesh drawn again unchanged is not converted again (Too Human's menu: about 1.3 million
 * vertices a frame, the convert step 15 s of every 20 on MAGNUS, 2026-11-06). The key is a hash of everything the conversion reads: the vertex bytes,
 * the layout and fetch words, the shader, and for a fetch from another stream its constant and the vertices the draw's indices reach there, with the
 * indices. A draw whose reads cannot all be hashed (past 64 MB, or memory not committed) is converted each time, as before. An entry not used for two
 * frames may be given up for a new one; past 512 MB nothing more is kept until a frame's sweep frees room */
#define VC_SLOTS 16384u
#define VC_BUDGET ((size_t)512 << 20)
static struct { unsigned long long key; unsigned n, nat, born, nu; volatile LONG frame; float *v; void *vb, *ib; u32 *ix; } s_vc[VC_SLOTS];   /* vb: the host's buffer of v, made at its first draw (xb_gpu_draw_kept);
                                                                                                         * nu: rows of a draw of distinct rows (XB_VTX_UNIQUE), ix its n entries' rows, ib their host index buffer */
static size_t s_vc_bytes;
static unsigned s_vc_swept = ~0u;
static SRWLOCK s_vc_lock = SRWLOCK_INIT;

static unsigned long long vc_mix(unsigned long long h, unsigned long long x)
{
    h = (h ^ x) * 0x9e3779b97f4a7c15ull;
    return h ^ (h >> 31);
}

static unsigned long long vc_bytes(u32 a, u32 n)   /* data_hash's whole words, and the last word when it hashes only those */
{
    return vc_mix(geometry_hash(a, n), (n & 7u) ? rd32(a + n - 4u) : 0u);
}

/* An indexed draw's vertices are gathered into one block only when they must be converted (XB_DRAW_FAST, on by default). The key then stands on what the
 * gather reads, the index bytes and the vertices between the lowest and highest index, in place of the gathered block's bytes: a mesh drawn again
 * unchanged costs two hashes and no copy. A draw whose indices span over four times its count is gathered at once, as before (its span is not hashed) */
static struct { u32 vb, stride, n, to; unsigned long long hash; u32 base, vlo, vhi, vok; } s_lazy;   /* n: vertices still to gather into "to", 0 none; hash: 0 the block's own bytes;
                                                                                        * vok: s_vindex runs vlo..vhi, base + the indices hashed in hash (new path only) */

static void lazy_gather(void)
{
    u32 i, k;
    for (i = 0; i < s_lazy.n; i++)
        for (k = 0; k < s_lazy.stride; k += 4) wr32(s_lazy.to + i * s_lazy.stride + k, rd32(s_lazy.vb + s_vindex[i] * s_lazy.stride + k));
    s_lazy.n = 0;
}

static unsigned long long vc_span(u32 a, u32 n)   /* every byte: data_hash's whole words and the last eight bytes (indices are 2 bytes each) */
{
    unsigned long long t = n >= 8u ? ((unsigned long long)rd32(a + n - 8u) << 32 | rd32(a + n - 4u)) : n >= 4u ? rd32(a + n - 4u) : n >= 2u ? rd16(a) : 0u;
    return vc_mix(geometry_hash(a, n), t);
}

static unsigned long long vcache_key(const XbDecl *d, unsigned n, unsigned nat, u32 p, u32 stride)
{
    unsigned long long h = 0xcbf29ce484222325ull, ix = 0;
    unsigned k, i;
    if (!n || (unsigned long long)n * stride > 0x4000000u || !guest_readable(p, n * stride)) return 0;
    h = vc_mix(vc_mix(vc_mix(h, s_lazy.hash ? s_lazy.hash : vc_bytes(p, n * stride)), (unsigned long long)n << 32 | nat), (unsigned long long)stride << 32 | s_vs_container);
    h = vc_mix(h, d == &s_from_fetch);
    for (k = 0; k < nat; k++) {
        u32 base, lo = ~0u, hi = 0, sz, at;
        h = vc_mix(h, (unsigned long long)d->el[k].offset << 32 | d->el[k].type);
        if (d != &s_from_fetch) continue;
        h = vc_mix(h, (unsigned long long)s_from_w1[k] << 32 | s_from_w2[k]);
        if (!s_from_stream[k]) continue;
        base = s_fetch_dev ? rd32(s_fetch_dev + XB_VERTEX_FETCH(s_from_stream[k])) & 0x1ffffffcu : 0;
        h = vc_mix(h, (unsigned long long)s_from_stream[k] << 32 | base);
        if (!base) continue;   /* read as absent, as stream_vertex does */
        sz = (s_from_w2[k] & 255u) * 4u;
        if (s_from_index[k]) {   /* an indexed fetch: all its index can reach (an 8-bit index 256 elements, a 16-bit one 65536), else not kept */
            u32 s = s_from_index[k], f = (s & 0x100u) ? 0u : (s_from_w1[s - 1u] >> 16) & 63u;
            u32 reach = (s & 0x100u) ? (s & 1u) + 1u : f == 6 ? 256u : (f == 25 || f == 26) ? 65536u : 0u;
            h = vc_mix(h, (unsigned long long)s << 32 | s_from_icomp[k]);
            at = base | 0x20000000u;
            if (!reach || (unsigned long long)reach * sz > 0x1000000u || !guest_readable(at, reach * sz + 16u)) return 0;
            h = vc_mix(vc_mix(h, (unsigned long long)reach << 32 | sz), vc_bytes(at, reach * sz + 16u));
            continue;
        }
        for (i = 0; i < n; i++) {
            u32 v = s_vindex ? s_vindex[i] : s_vfirst + i;
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
        at = (base | 0x20000000u) + lo * sz;
        if ((unsigned long long)(hi - lo + 1u) * sz > 0x1000000u || !guest_readable(at, (hi - lo + 1u) * sz + 16u)) return 0;
        h = vc_mix(vc_mix(h, (unsigned long long)lo << 32 | sz), vc_bytes(at, (hi - lo + 1u) * sz + 16u));
        if (!ix) {   /* the indices, once */
            ix = 0x84222325cbf29ce4ull;
            for (i = 0; i < n; i++) ix = vc_mix(ix, s_vindex ? s_vindex[i] : s_vfirst + i);
            h = vc_mix(h, ix);
        }
    }
    return h | 1u;
}

static float *vcache_find(unsigned long long key, unsigned n, unsigned nat, void ***vb, void ***ib, unsigned *nu, const u32 **ix)
{
    unsigned i = (unsigned)(key >> 50), j;
    float *v = 0;
    AcquireSRWLockShared(&s_vc_lock);
    for (j = 0; j < 16 && !v; j++, i = (i + 1u) & (VC_SLOTS - 1u))
        if (s_vc[i].v && s_vc[i].key == key && s_vc[i].n == n && s_vc[i].nat == nat) {
            if ((unsigned)s_vc[i].frame != s_frame) InterlockedExchange(&s_vc[i].frame, (LONG)s_frame);
            v = s_vc[i].v, *nu = s_vc[i].nu, *ix = s_vc[i].ix;
            /* Keep host buffers only once the same bytes survive into another frame. */
            if (s_vc[i].born != s_frame) *vb = &s_vc[i].vb, *ib = &s_vc[i].ib;
        }
    ReleaseSRWLockShared(&s_vc_lock);
    if (v) s_vc_hits += n;
    return v;
}

static size_t vc_size(unsigned n, unsigned nat, unsigned nu)   /* the block (n rows allocated, whatever nu) and a unique draw's remap */
{
    return (size_t)n * nat * 16u + (nu ? (size_t)n * 4u : 0u);
}

static void vc_drop(unsigned i)   /* under s_vc_lock */
{
    s_vc_bytes -= vc_size(s_vc[i].n, s_vc[i].nat, s_vc[i].nu);
    size_t rows = (size_t)s_vc[i].n * (s_vc[i].nat ? s_vc[i].nat : 1u);
    draw_release(s_vc[i].v, rows * 16u + 16u);
    draw_release(s_vc[i].ix, (size_t)s_vc[i].n * 4u);
    xb_gpu_buffer_free(s_vc[i].vb), xb_gpu_buffer_free(s_vc[i].ib);
    s_vc[i].v = 0, s_vc[i].ix = 0, s_vc[i].vb = 0, s_vc[i].ib = 0, s_vc[i].nu = 0;
}

static int vcache_keep(unsigned long long key, unsigned n, unsigned nat, float *v, unsigned nu, const u32 *ix)
{
    size_t bytes = vc_size(n, nat, nu);
    unsigned i, j, at = VC_SLOTS;
    u32 *own = 0;
    if (nu && (own = (u32 *)draw_alloc((size_t)n * 4u)) == 0) return 0;   /* the remap is the pool's: a kept draw has its own copy */
    if (own) memcpy(own, ix, (size_t)n * 4u);
    AcquireSRWLockExclusive(&s_vc_lock);
    if ((s_vc_bytes + bytes > VC_BUDGET || vc_recycle()) && s_vc_swept != s_frame) {   /* XB_VC_RECYCLE: every frame */   /* once a frame: give up what the last two frames did not draw */
        s_vc_swept = s_frame;
        for (i = 0; i < VC_SLOTS; i++)
            if (s_vc[i].v && (unsigned)s_vc[i].frame + 2u <= s_frame) vc_drop(i);
    }
    for (i = (unsigned)(key >> 50), j = 0; j < 16 && s_vc_bytes + bytes <= VC_BUDGET; j++, i = (i + 1u) & (VC_SLOTS - 1u))
        if (!s_vc[i].v || (unsigned)s_vc[i].frame + 2u <= s_frame) { at = i; break; }
    if (at < VC_SLOTS) {
        if (s_vc[at].v) vc_drop(at);
        s_vc[at].key = key, s_vc[at].n = n, s_vc[at].nat = nat, s_vc[at].born = s_frame, s_vc[at].frame = (LONG)s_frame, s_vc[at].v = v, s_vc[at].vb = 0;
        s_vc[at].nu = nu, s_vc[at].ix = own, s_vc[at].ib = 0, own = 0;
        s_vc_bytes += bytes;
    }
    ReleaseSRWLockExclusive(&s_vc_lock);
    free(own);
    return at < VC_SLOTS;
}
