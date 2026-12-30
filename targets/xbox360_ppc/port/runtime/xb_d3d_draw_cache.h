/* xb_d3d.c, XB_DRAW_CACHE (one translation unit with it, after a draw's layout, key and conversion): an indexed draw given the key of its last time when
 * nothing that key is made from has changed. Most of a frame's indexed draws are the last frame's again. The slow way checks and gathers their indices,
 * hashes them and the vertices and makes the key, only to find the rows it kept; a hit has the key at once and goes on from there (draw_issue, the same
 * code for both).
 *
 * What the key is made from, and how each is known to be the same:
 *  - the draw's arguments, shaders, declaration, stride and data addresses: compared (FdTag). The buffers' own headers are left out: a game may make
 *    new ones each frame over the same data, and only their data's address is read here;
 *  - the layout: the draw's inputs are worked out again (draw_layout, as the slow way does) and compared, with each stream's address and stride;
 *  - the bytes: every range the key hashed was noted with its write generation, asked before it was hashed (xb_d3d_hash.h). No page of it may have a
 *    later one now (xb_mem_write_gen);
 *  - a draw whose bone palettes the vertex shader reads (xb_d3d_vpal.h) has no palette in its key: their addresses are left out here too, and found
 *    again at every draw (vpal_begin). It must take the same variant as when the entry was made;
 *  - that the vertices are committed memory: asked again. Indices and hashed vertices that were given back have a new generation.
 * The vertex cache then says whether the rows are still kept. Any "no" is the slow way, as if this were not here.
 *
 * Never kept: a draw whose indices were not hashed whole, strips with restarts, calculated fetches, memory exports, keys by palette rows
 * (XB_VTX_REUSE), more than FD_INPUTS inputs or NOTE_RANGES ranges, a range that was written in this frame.
 * On by default, =0 off; also off with XB_VTX_CHECK, XB_DIAG_VTX, XB_VTX_OLD, XB_DRAW_FAST=0 and under the frame capture.
 * XB_DRAW_CACHE_CHECK=1: every hit goes the slow way instead, and the key it makes there is compared with the table's */
#define FD_SLOTS 8192u   /* direct-mapped, each thread its own */
#define FD_INPUTS 24u

typedef struct {
    u32 vs, ps, bound_vs, bound_decl, draw_decl, data, first, n, base, prim, wide, vb, stride, index_on;
} FdTag;

typedef struct { u32 s, base, stride; } FdStream;

typedef struct {
    FdTag t;
    u32 nat, nl, ns, nr, reach;   /* inputs; words of layout; streams; ranges; bytes of vertices asked for */
    unsigned long long key;       /* 0: empty */
    const XbVpalInfo *vp;         /* its variant, 0: none */
    u32 l[3u * FD_INPUTS];
    FdStream s[FD_INPUTS];
    HashNote r[NOTE_RANGES];
} FdDraw;

enum { FD_IDLE, FD_FILL, FD_CHECK };
static __declspec(thread) struct { int mode; FdDraw *e; FdTag t; u32 reach; } t_fdraw;
static struct { LONG64 hit, miss, changed, gone, fill, refused, checked, differ; unsigned said; } s_fd = {0, 0, 0, 0, 0, 0, 0, 0, ~0u};

static void draw_issue(unsigned prim, unsigned n, unsigned nat, u32 p, u32 stride, const XbShader *vs, const XbDecl *d, unsigned long long key, float *v, void **vb, void **ib,
                       int kept, int hit, int gp, LONG64 t0);

/* A draw's inputs in the order the shader fetches them: the declaration's elements, or the fetches the game patched. 0: the draw is skipped */
static XbDecl *draw_layout(const XbShader *vs, u32 p, u32 stride)
{
    static XbDecl empty_decl;
    XbDecl *d = vs && !vs->n_inputs ? &empty_decl : draw_decl(vs, p, stride);
#if defined(XB_D3D_HEADERS_2417) || defined(XB_GUEST_VERTEX_DECL)
    static __declspec(thread) XbDecl mapped;
    if (d && d != &s_from_fetch && vs->fetch_semantics[0]) {
        unsigned k, nat = vs->n_inputs;
        mapped.n = nat;
        for (k = 0; k < nat; k++) {
            unsigned e;
            for (e = 0; e < d->n; e++)
                if (1u + (d->el[e].usage | (d->el[e].index << 4)) == vs->fetch_semantics[k]) break;
            if (e < d->n) mapped.el[k] = d->el[e];
            else memset(&mapped.el[k], 0, sizeof mapped.el[k]), mapped.el[k].type = 0xffu;
#ifdef XB_GUEST_VERTEX_DECL
            if (e < d->n) mapped.el[k].type = guest_fetch_type(vs, k, mapped.el[k].type);
#endif
        }
        d = &mapped;
    }
#endif
    return d;
}

static int fdraw_check_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_DRAW_CACHE_CHECK"); on = e && e[0] == '1'; }
    return on;
}

static int fdraw_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("XB_DRAW_CACHE"), *g = getenv("XB_DIAG_VTX");
        int clear = !(g && *g) && !xb_gpu_skin_check() && !vtx_check_on() && !vtx_old() && xb_draw_fast();
        port_log("d3d draw cache (XB_DRAW_CACHE) %s%s\n", e && e[0] == '0' ? "off" : clear ? "on" : "off: a check or bring-up switch is set", fdraw_check_on() ? ", every hit checked" : "");
        on = !(e && e[0] == '0') && clear;
    }
    return on;
}

static void fdraw_log(void)   /* with XB_VTX_STATS or XB_DRAW_CACHE_CHECK, every 100 frames */
{
    if (s_frame % 100u || s_fd.said == s_frame || !(vtx_stats_on() || fdraw_check_on())) return;
    s_fd.said = s_frame;
    port_log("d3d draw cache to frame %u: %lld hits; %lld not in the table, %lld changed, %lld with no rows kept; %lld entries made, %lld refused\n", s_frame, s_fd.hit, s_fd.miss, s_fd.changed,
             s_fd.gone, s_fd.fill, s_fd.refused);
    if (fdraw_check_on()) port_log("draw cache check (XB_DRAW_CACHE_CHECK) at frame %u: %lld checked, %lld differ\n", s_frame, s_fd.checked, s_fd.differ);
}

/* The layout as words, and the streams the key reads besides the draw's own (vp: not its palettes'). 0: more than an entry holds */
static int fdraw_layout(const XbShader *vs, const XbDecl *d, int vp, u32 *l, u32 *nl, FdStream *s, u32 *ns)
{
    u32 k, j, nat = vs->n_inputs, fetch = d == &s_from_fetch;
    *nl = *ns = 0;
    if (!nat || nat > FD_INPUTS || nat > d->n) return 0;
    for (k = 0; k < nat; k++) {
        u32 at = fetch ? s_from_stream[k] : d->el[k].stream;
        if (fetch) l[(*nl)++] = s_from_w1[k], l[(*nl)++] = s_from_w2[k], l[(*nl)++] = s_from_index[k] << 8 | s_from_icomp[k] << 24 | at;
        else l[(*nl)++] = d->el[k].type, l[(*nl)++] = (u32)d->el[k].stream << 16 | d->el[k].offset;
        if (!at || (vp && s_from_index[k])) continue;
        for (j = 0; j < *ns && s[j].s != at; j++) {}
        if (j < *ns) continue;
        s[j].s = at, s[j].stride = !fetch && at < sizeof s_stream / sizeof s_stream[0] ? s_stream[at].stride : 0;
        s[j].base = s_fetch_dev ? rd32(s_fetch_dev + (fetch ? XB_VERTEX_FETCH(at) : 8u * (0xefu - at))) & 0x1ffffffcu : 0;
        ++*ns;
    }
    return 1;
}

static FdDraw *fdraw_slot(const FdTag *t)
{
    unsigned long long h = vc_mix(0x9e3779b97f4a7c15ull, (unsigned long long)t->vs << 32 | t->ps);
    h = vc_mix(vc_mix(h, (unsigned long long)t->data << 32 | t->first), (unsigned long long)t->n << 32 | t->base);
    h = vc_mix(h, (unsigned long long)t->vb << 32 | t->bound_decl);
    return (FdDraw *)t_fd_table + ((u32)(h >> 40) & (FD_SLOTS - 1u));
}

static const XbDecl *fdraw_same(const FdDraw *e, const XbShader *vs)   /* its layout, 0: something changed */
{
    u32 l[3u * FD_INPUTS], nl, ns, k;
    FdStream s[FD_INPUTS];
    const XbDecl *d;
    for (k = 0; k < e->nr; k++) {
        unsigned long long now, top = xb_mem_write_gen(e->r[k].a, e->r[k].n, &now);
        if (top == ~0ull || top > e->r[k].gen) return 0;
    }
    if (e->reach && !guest_readable(e->t.vb + e->t.base * e->t.stride, e->reach)) return 0;
    d = draw_layout(vs, e->t.vb, e->t.stride);
    if (!d || !fdraw_layout(vs, d, e->vp != 0, l, &nl, s, &ns)) return 0;
    return nl == e->nl && ns == e->ns && !memcmp(l, e->l, nl * sizeof *l) && !memcmp(s, e->s, ns * sizeof *s) ? d : 0;
}

/* An indexed draw, its stream 0 found: 1 when it was drawn from the table. Else the slow way runs, and fills the slot at its key (or checks the hit) */
static int fdraw_try(u32 prim, u32 base, u32 first, u32 n, u32 data, u32 wide, u32 stride, u32 vb)
{
    const XbShader *vs;
    const XbDecl *d;
    const XbVpalInfo *vp;
    unsigned nat;
    FdDraw *e;
    FdTag t;
    float *v;
    void **kvb = 0, **kib = 0;
    LONG64 t0;
    t_fdraw.mode = FD_IDLE, t_note.on = 0;
    if (!fdraw_on() || g_fcap_on || s_log_left > 0 || !n || !stride || (prim == 6u && xb_rs(328))) return 0;
    vs = xb_shader_find(s_vs_container);
    if (!vs || !vs->n_inputs || vs->memexport || vs->fetch_divisor) return 0;
    if (!t_fd_table && (t_fd_table = calloc(FD_SLOTS, sizeof(FdDraw))) == 0) return 0;
    fdraw_log();
    t.vs = s_vs_container, t.ps = s_ps_container, t.bound_vs = s_bound_vs, t.bound_decl = s_bound_decl, t.draw_decl = s_draw_decl;
    t.data = data, t.first = first, t.n = n, t.base = base, t.prim = prim, t.wide = wide, t.vb = vb, t.stride = stride, t.index_on = (u32)vfetch_index_on();
    e = fdraw_slot(&t);
    t_fdraw.e = e, t_fdraw.t = t, t_fdraw.mode = FD_FILL;
    if (!e->key || memcmp(&e->t, &t, sizeof t)) { s_fd.miss++; return 0; }
    t0 = PART_START(PART_CONVERT);
    if ((d = fdraw_same(e, vs)) == 0) {
        PART_END(PART_CONVERT, t0), s_part_now = 0, s_fd.changed++;
        return 0;
    }
    if (fdraw_check_on()) {
        PART_END(PART_CONVERT, t0), s_part_now = 0, t_fdraw.mode = FD_CHECK;
        return 0;
    }
    s_vu.nu = 0, s_vu.at = 0, nat = vs->n_inputs;
    vp = vpal_begin(vs, d, prim, n, &nat);
    if (vp != e->vp || (v = vcache_find(e->key, n, e->nat, &kvb, &kib, &s_vu.nu, &s_vu.at)) == 0) {
        if (vp) vpal_end();
        PART_END(PART_CONVERT, t0), s_part_now = 0, s_fd.gone++;
        return 0;
    }
    t_fdraw.mode = FD_IDLE, s_fd.hit++;
    s_draw_n = n, s_draw_inputs = e->nat, s_draw_prim = prim, s_part_draws++, s_part_verts += n;
    s_vr_key = 0, t_vk_s = 0;
    if (vp) vpal_ready(e->key, n, vb, stride, v);
    draw_issue(prim, n, e->nat, vb, stride, vs, d, e->key, v, kvb, kib, 1, 1, 0, t0);
    if (vp) vpal_end();
    return 1;
}

static void fdraw_arm(u32 reach)   /* the slow way, the draw's indices checked: the ranges hashed from here to its key are noted */
{
    if (t_fdraw.mode == FD_IDLE) return;
    t_fdraw.reach = reach, t_note.on = 1, t_note.bad = 0, t_note.n = 0;
}

/* draw_vertices, its key made, before the vertex cache is asked */
static void fdraw_seen(const XbShader *vs, const XbDecl *d, unsigned long long key, unsigned nat)
{
    FdDraw *e = t_fdraw.e;
    int mode = t_fdraw.mode, laid;
    if (!t_note.on) return;
    t_note.on = 0, t_fdraw.mode = FD_IDLE;
    if (mode == FD_CHECK) {
        s_fd.checked++;
        if (key != e->key || nat != e->nat) {
            if (s_fd.differ++ < 32)
                port_log("draw cache check DIFFERS frame %u: shader %08x, %u indices from %u at %08x, base %u, vertices %08x stride %u, key %016llx kept %016llx\n", s_frame, e->t.vs, e->t.n,
                         e->t.first, e->t.data, e->t.base, e->t.vb, e->t.stride, key, e->key);
        }
        return;
    }
    e->key = 0;   /* empty until whole */
    if (s_vp_info) vpal_restore();   /* the layout is every fetch's */
    laid = fdraw_layout(vs, d, s_vp_info != 0, e->l, &e->nl, e->s, &e->ns);
    if (s_vp_info) vpal_compact(s_vp_info);
    if (!key || t_note.bad || !t_note.n || !s_lazy.hash || s_strip.active || s_vr_key || !laid) {
        s_fd.refused++;
        return;
    }
    e->t = t_fdraw.t, e->vp = s_vp_info, e->nat = nat, e->reach = t_fdraw.reach, e->nr = t_note.n;
    memcpy(e->r, t_note.r, t_note.n * sizeof *e->r);
    e->key = key;
    s_fd.fill++;
}

static void fdraw_done(void)   /* the slow way is over: a draw it skipped before its key leaves the slot as it was */
{
    if (t_fdraw.mode == FD_CHECK && t_note.on) {
        s_fd.checked++;
        if (s_fd.differ++ < 32) port_log("draw cache check DIFFERS frame %u: the slow way skipped the draw, shader %08x\n", s_frame, t_fdraw.t.vs);
    }
    t_fdraw.mode = FD_IDLE, t_note.on = 0;
}
