/* Every byte of n at a, whatever n (vc_span's tail left bytes 0..1 out when n is 6, a 3-index draw), and n itself */
static unsigned long long vx_span(u32 a, u32 n)
{
    unsigned long long t = 0;
    u32 r = n & 7u, j;
    for (j = 0; j < r; j++) t = t << 8 | rd8(a + (n - r) + j);
    return vc_mix(vc_mix(geometry_hash(a, n), t), n);
}

/* vcache_key with the per-vertex work taken out. vcache_key hashed the draw's vertex numbers one at a time (a multiply chain a vertex) and walked
 * them again for the lowest and highest once per stream read from another buffer: on Too Human's menu, about 1.3 million vertices a frame, that was
 * vcache_key's 6.9 ms of the game thread (MAGNUS, 2026-11-13). The numbers are fixed by less, so the key stands on that:
 *  - in order (no s_vindex): first + i for i < n, so the first vertex and n;
 *  - an indexed draw whose indices are hashed in s_lazy.hash (every byte, vx_span): that hash and the base vertex (s_vindex[i] = base + index i);
 *  - else (an index span too wide to hash) the numbers one by one, as before.
 * The lowest and highest come once a draw, from the gather's own loop when it had them. Every other input is hashed exactly as vcache_key does */
static __declspec(thread) unsigned long long s_vr_key;   /* XB_VTX_REUSE: the draw's key without its palette rows (K), 0 when it reads none */

/* XB_KEY_SHARE (on by default; =0 the shader's address is in the key, as before): a mesh drawn by its shadow, depth and colour shaders is converted and
 * sent once. The key hashes everything the conversion reads: the layout, each fetch's words, stream, index source and base, and the bytes. The one
 * other thing a shader gives it, a fetch divisor, has a key of its own (v7_key_div) */
static u32 key_shader(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_KEY_SHARE"); on = !(e && e[0] == '0'); }
    return on ? 0 : s_vs_container;
}

static unsigned long long vcache_key_fast(const XbDecl *d, unsigned n, unsigned nat, u32 p, u32 stride)
{
    unsigned long long h = 0xcbf29ce484222325ull, ix;
    unsigned k, i, have_span = 0, have_ix = 0, rows = 0;
    u32 lo = ~0u, hi = 0;
    s_vr_key = 0, t_vk_pal = t_vk_s = 0;   /* XB_VTX_KEEP: the palettes' bytes and S (xb_d3d_vkeep.h) */
    if (!n || (unsigned long long)n * stride > 0x4000000u || !guest_readable(p, n * stride)) return 0;
    h = vc_mix(vc_mix(vc_mix(h, s_lazy.hash ? s_lazy.hash : vc_bytes(p, n * stride)), (unsigned long long)n << 32 | nat), (unsigned long long)stride << 32 | key_shader());
    h = vc_mix(h, d == &s_from_fetch);
    for (k = 0; k < nat; k++) {
        u32 base, sz, at;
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
            if (vtx_reuse()) {   /* the rows it reads are hashed by vrows_key, every byte of them; their rows come from the bytes hashed here */
                if (!reach) return 0;
                h = vc_mix(h, (unsigned long long)reach << 32 | sz), rows = 1;
                continue;
            }
            if (!reach || (unsigned long long)reach * sz > 0x1000000u || !guest_readable(at, reach * sz + 16u)) return 0;
            h = vk_pal(h, (unsigned long long)reach << 32 | sz, vc_bytes(at, reach * sz + 16u));   /* XB_VTX_KEEP: a palette's bytes go after S */
            continue;
        }
        if (!have_span) {   /* the draw's lowest and highest vertex number, once */
            have_span = 1;
            if (!s_vindex && s_vfirst + (n - 1u) >= s_vfirst) lo = s_vfirst, hi = s_vfirst + (n - 1u);
            else if (s_vindex && s_lazy.vok) lo = s_lazy.vlo, hi = s_lazy.vhi;
            else
                for (i = 0; i < n; i++) {
                    u32 v = s_vindex ? s_vindex[i] : s_vfirst + i;
                    if (v < lo) lo = v;
                    if (v > hi) hi = v;
                }
        }
        at = (base | 0x20000000u) + lo * sz;
        if ((unsigned long long)(hi - lo + 1u) * sz > 0x1000000u || !guest_readable(at, (hi - lo + 1u) * sz + 16u)) return 0;
        h = vc_mix(vc_mix(h, (unsigned long long)lo << 32 | sz), vc_bytes(at, (hi - lo + 1u) * sz + 16u));
        if (!have_ix) {   /* the vertex numbers, once */
            have_ix = 1;
            if (!s_vindex) ix = vc_mix(vc_mix(0x5d0f1a2b3c4d5e6full, s_vfirst), n);
            else if (s_lazy.vok && s_lazy.hash) ix = vc_mix(vc_mix(0x6e1f2a3b4c5d6e7full, s_lazy.hash), s_lazy.base);
            else
                for (ix = 0x84222325cbf29ce4ull, i = 0; i < n; i++) ix = vc_mix(ix, s_vindex[i]);
            h = vc_mix(h, ix);
        }
    }
    if (rows) s_vr_key = h | 1u;
    return vk_end(h);   /* h | 1, or with XB_VTX_KEEP S and then the palettes' bytes */
}

/* XB_VTX_REUSE: the palette rows a draw read. A draw with an indexed fetch is keyed by vcache_key_fast without the palette (K: the vertex bytes, layout,
 * fetch words, shader, each palette's address) and then by every byte of the rows its conversion read, kept per K in s_vr. Which rows a draw reads follows
 * from the bytes in K (the index is an earlier fetch's converted value) and, for an index read from a palette, from rows in the ranges: so equal bytes there
 * give the same conversion. A draw whose rows are not known yet, or that read a row outside the ranges kept or an absent one, is converted and not kept;
 * the next one is. Each range is the union of every row read from one palette, offset and 16 bytes included */
#define VR_SLOTS 4096u
typedef struct { unsigned long long k; u32 n, base[8], a0[8], a1[8]; } VxRows;
static VxRows s_vr[VR_SLOTS];
static __declspec(thread) VxRows s_vr_cur;    /* the rows the key was made from (s_vr_known) */
static __declspec(thread) int s_vr_known;
static LONG64 s_vr_new;   /* draws whose rows were not known (XB_VTX_STATS) */

static void vrows_begin(unsigned nat)   /* before a draw's conversion: rows tracked by stream_indexed */
{
    unsigned k;
    for (k = 0; k < nat && k < 32; k++) s_ix_lo[k] = ~0u, s_ix_hi[k] = 0;
    s_ix_absent = 0, s_ix_track = s_vr_key != 0;
}

static unsigned long long vrows_key(unsigned long long key)   /* K and the rows' bytes, or 0 (rows not known: converted, not kept) */
{
    unsigned i = (unsigned)(key >> 52) & (VR_SLOTS - 1u), j, found = 0;
    unsigned long long h = key;
    AcquireSRWLockShared(&s_vc_lock);
    for (j = 0; j < 8 && !found; j++, i = (i + 1u) & (VR_SLOTS - 1u))
        if (s_vr[i].k == key) s_vr_cur = s_vr[i], found = 1;
    ReleaseSRWLockShared(&s_vc_lock);
    s_vr_known = 0;
    if (!found) { s_vr_new++; return 0; }
    for (j = 0; j < s_vr_cur.n; j++) {
        u32 a = s_vr_cur.a0[j], len = s_vr_cur.a1[j] - a;
        if (len > 0x1000000u || !guest_readable(a, len)) return 0;
        h = vc_mix(h, vx_span(a, len));
    }
    s_vr_known = 1;
    return h | 1u;
}

static int vrows_note(unsigned nat)   /* after the conversion: 1 when it read only rows inside the ranges its key hashed; else the ranges are kept for the next draw */
{
    VxRows r;
    unsigned k, j, in = 1;
    s_ix_track = 0;
    if (s_ix_absent) return 0;   /* a row past committed memory: as before, such a draw is not kept */
    memset(&r, 0, sizeof r);
    r.k = s_vr_key;
    for (k = 0; k < nat && k < 32; k++) {
        u32 base, sz, a0, a1;
        if (!s_from_stream[k] || !s_from_index[k] || s_ix_lo[k] > s_ix_hi[k]) continue;
        base = (rd32(s_fetch_dev + XB_VERTEX_FETCH(s_from_stream[k])) & 0x1ffffffcu) | 0x20000000u, sz = (s_from_w2[k] & 255u) * 4u;
        if ((unsigned long long)base + (unsigned long long)s_ix_hi[k] * sz + s_from_fetch.el[k].offset + 16u > 0x100000000ull) return 0;
        a0 = base + s_ix_lo[k] * sz + s_from_fetch.el[k].offset, a1 = base + s_ix_hi[k] * sz + s_from_fetch.el[k].offset + 16u;
        for (j = 0; j < r.n && r.base[j] != base; j++) {}
        if (j == r.n) {
            if (r.n == 8) return 0;
            r.base[j] = base, r.a0[j] = a0, r.a1[j] = a1, r.n++;
        } else {
            if (a0 < r.a0[j]) r.a0[j] = a0;
            if (a1 > r.a1[j]) r.a1[j] = a1;
        }
    }
    for (j = 0; j < r.n && in; j++) {   /* inside the ranges the key hashed */
        for (k = 0; k < s_vr_cur.n && !(s_vr_cur.base[k] == r.base[j] && s_vr_cur.a0[k] <= r.a0[j] && r.a1[j] <= s_vr_cur.a1[k]); k++) {}
        in = k < s_vr_cur.n;
    }
    if (s_vr_known && in) return 1;
    {
        unsigned i = (unsigned)(r.k >> 52) & (VR_SLOTS - 1u), at = i;
        AcquireSRWLockExclusive(&s_vc_lock);
        for (j = 0; j < 8; j++, i = (i + 1u) & (VR_SLOTS - 1u))
            if (s_vr[i].k == r.k || !s_vr[i].k) { at = i; break; }
        s_vr[at] = r;   /* a full probe overwrites its first slot */
        ReleaseSRWLockExclusive(&s_vc_lock);
    }
    return 0;
}

/* XB_VTX_CHECK=1: every draw's rows (kept or converted now) against vtx_convert_old's fresh conversion of the guest memory as it is at the draw.
 * Counted per run and logged every 50 frames: draws, vertices, bytes compared, bytes and draws that differ, and a hash of all bytes of each side */
static int vtx_check_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_VTX_CHECK"); on = e && (*e == '1' || *e == '2') ? *e - '0' : 0; }   /* 2: only the draws converted now */
    return on;
}

static struct { LONG64 draws, verts, bytes, bad_bytes, bad_draws, hits, uniq; unsigned long long h_new, h_ref; unsigned window; } s_vx_chk = {0, 0, 0, 0, 0, 0, 0, 0, 0, ~0u};

static unsigned long long vx_host_hash(unsigned long long h, const float *v, size_t bytes)   /* every byte of the host rows */
{
    const unsigned char *b = (const unsigned char *)v;
    size_t i;
    for (i = 0; i + 8 <= bytes; i += 8) {
        unsigned long long w;
        memcpy(&w, b + i, 8);
        h = vc_mix(h, w);
    }
    for (; i < bytes; i++) h = vc_mix(h, b[i]);
    return vc_mix(h, bytes);
}

static void vtx_check_draw(const XbDecl *d, unsigned n, unsigned nat, u32 p, u32 stride, const float *v, int hit)   /* v: the draw's rows (s_vu: its distinct rows) */
{
    size_t bytes = (size_t)n * (nat ? nat : 1) * 16u, i, bad = 0;   /* the whole block, a draw with no inputs' zeroed rows too */
    float *r, *e = 0;
    if (hit && vtx_check_on() == 2) return;
    if (s_lazy.n) lazy_gather();   /* the old loop reads stream 0 from the gathered block */
    r = (float *)calloc((size_t)n * (nat ? nat : 1) * 4, sizeof(float));
    vtx_convert_old(d, n, nat, p, stride, r);
    if (s_vu.nu) {   /* XB_VTX_UNIQUE: each entry's row rebuilt from the distinct rows and the remap, the stream the host's index buffer draws */
        if ((e = (float *)malloc(bytes)) == 0) xb_stop("d3d_draw", "no memory for the vertex check", (u32)bytes);
        for (i = 0; i < n; i++) memcpy(e + i * nat * 4u, v + (size_t)s_vu.at[i] * nat * 4u, (size_t)nat * 16u);
        v = e, s_vx_chk.uniq++;
    }
    for (i = 0; i < bytes; i++) bad += ((const unsigned char *)v)[i] != ((const unsigned char *)r)[i];
    s_vx_chk.draws++, s_vx_chk.verts += n, s_vx_chk.bytes += (LONG64)bytes, s_vx_chk.hits += hit;
    s_vx_chk.h_new = vx_host_hash(s_vx_chk.h_new, v, bytes), s_vx_chk.h_ref = vx_host_hash(s_vx_chk.h_ref, r, bytes);
    if (bad) {
        s_vx_chk.bad_bytes += (LONG64)bad, s_vx_chk.bad_draws++;
        if (s_vx_chk.bad_draws <= 12) {
            for (i = 0; i < bytes && ((const unsigned char *)v)[i] == ((const unsigned char *)r)[i]; i++) {}
            port_log("vtx check MISMATCH frame %u: %u bytes of %u differ (%s, %u vertices, %u inputs, stride %u, shader %08x, %s); first at vertex %u input %u: new %08x ref %08x\n",
                     s_frame, (unsigned)bad, (unsigned)bytes, hit ? "kept" : "converted", n, nat, stride, s_vs_container, s_vindex ? "indexed" : "in order",
                     (unsigned)(i / 16u / (nat ? nat : 1)), (unsigned)(i / 16u % (nat ? nat : 1)), ((const u32 *)v)[i / 4], ((const u32 *)r)[i / 4]);
        }
    }
    free(r), free(e);
    if (s_frame / 50u != s_vx_chk.window) {
        s_vx_chk.window = s_frame / 50u;
        port_log("vtx check to frame %u (%s path): %lld draws (%lld kept, %lld from distinct rows), %lld vertices, %lld bytes compared, %lld bytes differ in %lld draws; hash new %016llx ref %016llx\n",
                 s_frame, vtx_old() ? "old" : "new", (long long)s_vx_chk.draws, (long long)s_vx_chk.hits, (long long)s_vx_chk.uniq, (long long)s_vx_chk.verts, (long long)s_vx_chk.bytes,
                 (long long)s_vx_chk.bad_bytes, (long long)s_vx_chk.bad_draws, s_vx_chk.h_new, s_vx_chk.h_ref);
    }
}

/* XB_VTX_STATS=1: the vertex cache's hits and misses, logged every 50 frames for the 50 just ended (one test of a flag a draw when off). Draws and
 * vertices drawn say whether two runs are on the same scene; kept against converted says how often the key found the last frames' rows. Converted
 * vertices are split by why they were not kept (no key, no room) and by whether the draw reads an indexed fetch (a bone palette, hashed whole) */
static int vtx_stats_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_VTX_STATS"); on = e && *e == '1'; }
    return on;
}

static struct { LONG64 draws, verts, hit_draws, hit_verts, conv_draws, conv_verts, nokey, full, ixf_draws, ixf_verts, u_draws, u_ents, u_rows; unsigned window, from; } s_vx_st = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, ~0u, 0};

static void vtx_stats_draw(const XbDecl *d, unsigned n, unsigned nat, unsigned long long key, int kept, int hit)
{
    unsigned k, ixf = 0;
    if (s_frame / 50u != s_vx_st.window) {
        if (s_vx_st.window != ~0u)
            port_log("vtx stats frames %u-%u (%s path%s): %lld draws %lld vertices; kept %lld draws %lld vertices; converted %lld draws %lld vertices (%.0f a frame; %lld no key, %lld no room; %lld draws %lld vertices reading an indexed fetch; palette rows not known yet %lld draws in all; distinct rows %lld draws, %lld entries as %lld rows)\n",
                     s_vx_st.from, s_frame - 1u, vtx_old() ? "old" : "new", vtx_reuse() ? ", reuse" : "", (long long)s_vx_st.draws, (long long)s_vx_st.verts, (long long)s_vx_st.hit_draws, (long long)s_vx_st.hit_verts,
                     (long long)s_vx_st.conv_draws, (long long)s_vx_st.conv_verts, (double)s_vx_st.conv_verts / (double)(s_frame > s_vx_st.from ? s_frame - s_vx_st.from : 1u),
                     (long long)s_vx_st.nokey, (long long)s_vx_st.full, (long long)s_vx_st.ixf_draws, (long long)s_vx_st.ixf_verts, (long long)s_vr_new,
                     (long long)s_vx_st.u_draws, (long long)s_vx_st.u_ents, (long long)s_vx_st.u_rows);
        if (s_vx_st.window != ~0u) {   /* the textures of the same frames, and why each decode happened (xb_d3d_tex.h fetch_texture) */
            static LONG64 dec_was, same_was;
            port_log("tex stats frames %u-%u: %lld decodes, %lld unchanged and kept; new key %lld (%lld texels), bytes changed %lld (%lld texels), not hashable %lld (%lld texels), table full %lld (%lld texels)\n",
                     s_vx_st.from, s_frame - 1u, (long long)(s_tex_decodes - dec_was), (long long)(s_tex_same - same_was), (long long)s_td_n[0], (long long)s_td_tx[0],
                     (long long)s_td_n[1], (long long)s_td_tx[1], (long long)s_td_n[2], (long long)s_td_tx[2], (long long)s_td_n[3], (long long)s_td_tx[3]);
            dec_was = s_tex_decodes, same_was = s_tex_same;
            memset(s_td_n, 0, sizeof s_td_n), memset(s_td_tx, 0, sizeof s_td_tx);
        }
        memset(&s_vx_st, 0, sizeof s_vx_st);
        s_vx_st.window = s_frame / 50u, s_vx_st.from = s_frame;
    }
    s_vx_st.draws++, s_vx_st.verts += n;
    if (hit) { s_vx_st.hit_draws++, s_vx_st.hit_verts += n; return; }
    s_vx_st.conv_draws++, s_vx_st.conv_verts += n;
    if (s_vu.nu) s_vx_st.u_draws++, s_vx_st.u_ents += n, s_vx_st.u_rows += s_vu.nu;
    if (!key) s_vx_st.nokey += n;
    else if (!kept) s_vx_st.full += n;
    if (d == &s_from_fetch)
        for (k = 0; k < nat; k++) ixf |= s_from_stream[k] && s_from_index[k];
    if (ixf) s_vx_st.ixf_draws++, s_vx_st.ixf_verts += n;
}
