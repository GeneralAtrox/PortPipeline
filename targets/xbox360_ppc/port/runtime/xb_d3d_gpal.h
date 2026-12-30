/* xb_d3d.c, XB_GPU_PAL (on by default, =0 off): a skinned draw's bone palette inputs filled on the host GPU, not converted row by row (one translation unit with xb_d3d.c,
 * after xb_d3d_vconv.h; the GPU half is xb_gpu_pal.h). Off, nothing here runs and the key, conversion and calls are as before.
 *
 * Measured first (Too Human gameplay, 2026-12-20, all render switches on): the conversion still made each frame is the skinned meshes': draws whose
 * key changes only because their bone palette moved. Their rows are a function of S (vcache_key_fast without the palettes' bytes, xb_d3d_vkeep.h)
 * and of the palette bytes; every input but the palette inputs (mode 2 in xb_vconv.c) depends on S alone, and so does the index each palette input
 * reads (an earlier input of the same vertex, or one constant). So per S (with the draw's count, inputs and primitive) the CPU converts the draw
 * once, in full, as it always did, and keeps on the host GPU those rows and, for each row and palette input, the palette row it reads: the index
 * vc_indexed computes from the same float (rounded or floored, 0 <= x < 2^24), or the input's absent row. Each draw after that only decodes the
 * palette elements the draw can reach, with xb_vconv_run's own decoders (mode 0 over the palette: the same bytes, the same tables, the same
 * shuffle), and the compute shader copies words. Every byte the host draws from is the byte the CPU path would have made.
 *
 * Taken only for a draw the plan covers (vtx_convert_fast) whose rows go straight to the host as one block: not a quad list or fan (expanded on the
 * CPU), not a strip with cuts, not memory export, not under the frame capture or XB_DRAW_AB, at least 128 entries (the projection tests that read
 * a draw's rows look only at draws of 3 to 112 entries, so none of them can see that there are no rows here), every palette input indexed from an
 * input that is not itself a palette input, no index past what one ask found committed (else stream_element's slow ask). Anything else, and any
 * failure to make or fill the GPU block, takes the CPU path for that draw, counted by reason (XB_VTX_STATS=1, every 100 frames).
 * XB_GPU_PAL_CHECK=1: every made block is read back and handed to XB_VTX_CHECK as the draw's rows, so the old loop checks the GPU's bytes */
static int gpal_check(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_GPU_PAL_CHECK"); on = e && e[0] == '1'; }
    return on;
}

int xb_gpu_pal_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("XB_GPU_PAL"), *ab = getenv("XB_DRAW_AB");
        on = !(e && e[0] == '0') && vtx_conv_new() && !vtx_reuse() && !(ab && *ab && *ab != '0');
        if (on) port_log("gpu palette (XB_GPU_PAL): skinned draws' palette inputs filled on the host GPU%s\n", gpal_check() ? ", every block read back (XB_GPU_PAL_CHECK)" : "");
    }
    return on;
}
static int gpal_on(void) { return xb_gpu_pal_on(); }

#define GP_SLOTS 2048u
typedef struct {
    unsigned long long s;
    u32 n, nat, prim, rows, npal, bad, frame, bytes;
    void *gpu, *ib;
    u32 *remap;              /* XB_VTX_UNIQUE: each entry's row (rows < n), else 0 */
    u32 k[32], tab[32];      /* palette input j: its input number, and its table's rows (the elements it reaches, then its absent row) */
} Gpal;
static Gpal s_gp[GP_SLOTS];
static SRWLOCK s_gp_lock = SRWLOCK_INIT;
static unsigned s_gp_swept = ~0u;
static unsigned long long s_gp_bytes;
static __declspec(thread) Gpal *t_gp_entry;   /* the block gpal_try filled, for gpal_issue's kept index buffer */
enum { GPF_SHAPE, GPF_PLAN, GPF_INPUTS, GPF_ROOM, GPF_FILL, GPF_N };
static LONG64 s_gp_draws, s_gp_verts, s_gp_new, s_gp_fb[GPF_N], s_gp_tab;
static const char *const s_gp_why[GPF_N] = {"draw shape", "no plan", "inputs not covered", "no room", "GPU fill"};

static void gp_drop(Gpal *e)
{
    xb_gpu_pal_free(e->gpu), xb_gpu_buffer_free(e->ib), free(e->remap);
    s_gp_bytes -= e->bytes;
    memset(e, 0, sizeof *e);
}

static void gp_log(void)
{
    static unsigned said = ~0u;
    unsigned j;
    char why[256];
    int at = 0;
    if (!vtx_stats_on() || s_frame % 100u || said == s_frame) return;
    said = s_frame;
    for (j = 0; j < GPF_N; j++) at += sprintf_s(why + at, sizeof why - at, "%s%s %lld", j ? ", " : "", s_gp_why[j], (long long)s_gp_fb[j]);
    port_log("gpu palette (XB_GPU_PAL) to frame %u: %lld draws %lld vertices filled on the GPU (%lld blocks made, %.1f MB kept, %lld palette rows sent); CPU path for %s\n",
             s_frame, (long long)s_gp_draws, (long long)s_gp_verts, (long long)s_gp_new, (double)s_gp_bytes / 1048576.0, (long long)s_gp_tab, why);
}

static Gpal *gp_slot(unsigned long long s, unsigned n, unsigned nat, unsigned prim, int make)   /* under s_gp_lock, exclusive when make */
{
    unsigned i = (unsigned)(s >> 53) & (GP_SLOTS - 1u), j, at = ~0u;
    for (j = 0; j < 8; j++, i = (i + 1u) & (GP_SLOTS - 1u)) {
        Gpal *e = &s_gp[i];
        if (e->s == s && e->n == n && e->nat == nat && e->prim == prim) return e;
        if (!make || (at != ~0u && !s_gp[at].s)) continue;
        if (!e->s) at = i;   /* an empty slot, else the one drawn longest ago (never one drawn this frame) */
        else if (e->frame != s_frame && (at == ~0u || e->frame < s_gp[at].frame)) at = i;
    }
    if (!make || at == ~0u) return 0;
    if (s_gp[at].s) gp_drop(&s_gp[at]);
    return &s_gp[at];
}

static void gp_sweep(void)   /* once a frame: blocks not drawn for 120 frames give their memory back */
{
    unsigned i;
    if (s_gp_swept == s_frame) return;
    AcquireSRWLockExclusive(&s_gp_lock);
    if (s_gp_swept != s_frame)
        for (s_gp_swept = s_frame, i = 0; i < GP_SLOTS; i++)
            if (s_gp[i].s && s_frame - s_gp[i].frame > 120u) gp_drop(&s_gp[i]);
    ReleaseSRWLockExclusive(&s_gp_lock);
}

/* A new block: the rows the CPU just made (v, rows of them) and, for each palette input, the index each row reads. 0: the inputs are not covered */
static int gp_make(Gpal *e, const XbVcEl *el, const float *v, unsigned rows)
{
    unsigned j, r, k, nat = e->nat;
    u32 *ix, top[32];
    for (e->npal = 0, k = 0; k < nat; k++)
        if (el[k].mode == 2) {
            if (!el[k].reach || (el[k].isrc < nat && el[el[k].isrc].mode == 2)) return 0;
            e->k[e->npal++] = k;
        }
    if (!e->npal || (ix = (u32 *)malloc((size_t)rows * e->npal * 4u)) == 0) return 0;
    for (j = 0; j < e->npal; j++) top[j] = 0;
    for (r = 0; r < rows; r++)
        for (j = 0; j < e->npal; j++) {   /* vc_indexed (xb_vconv.c), its absent case kept as ~0 until the table's size is known */
            const XbVcEl *x = &el[e->k[j]];
            float f = x->isrc < e->k[j] ? v[((size_t)r * nat + x->isrc) * 4u + x->icomp] : x->ix;
            u32 at;
            if (x->round) f = f + 0.5f;
            at = !(f >= 0.0f && f < 16777216.0f) ? ~0u : (u32)f;
            if (at != ~0u && at >= x->reach) { free(ix); return 0; }   /* stream_element's ask: the CPU path */
            if (at != ~0u && at + 1u > top[j]) top[j] = at + 1u;
            ix[(size_t)r * e->npal + j] = at;
        }
    for (r = 0; r < rows; r++)
        for (j = 0; j < e->npal; j++)
            if (ix[(size_t)r * e->npal + j] == ~0u) ix[(size_t)r * e->npal + j] = top[j];   /* the absent row, after the elements */
    for (j = 0; j < e->npal; j++) e->tab[j] = top[j] + 1u;
    e->rows = rows;
    e->gpu = xb_gpu_pal_make(v, rows, nat, ix, e->npal);
    free(ix);
    if (!e->gpu) return 0;
    e->bytes = rows * nat * 16u + rows * e->npal * 4u, s_gp_bytes += e->bytes;
    return 1;
}

/* draw_vertices, a draw not in the vertex cache: 1 when the GPU made its rows (*vout: the block read back with XB_GPU_PAL_CHECK, else 0) */
static int gpal_try(unsigned prim, unsigned n, unsigned nat, u32 p, u32 stride, const XbShader *vs, float **vout)
{
    XbVcEl el[32];
    float *v = 0, tabrow[4], *tab;
    Gpal *e, tmp;
    unsigned j, total = 0;
    u32 col[32], tbase[32];
    int ok;
    memset(&tmp, 0, sizeof tmp);
    *vout = 0;
    if (!gpal_on() || !t_vk_s || !nat) return 0;
    gp_sweep(), gp_log();
    if (prim == 5 || prim == 13 || prim == 8 || s_strip.active || n < 128u || vs->memexport || g_fcap_on || !xb_draw_fast() || nat > 32) { s_gp_fb[GPF_SHAPE]++; return 0; }
    AcquireSRWLockShared(&s_gp_lock);
    if ((e = gp_slot(t_vk_s, n, nat, prim, 0)) != 0) tmp = *e;
    ReleaseSRWLockShared(&s_gp_lock);
    if (e && tmp.bad) { s_gp_fb[GPF_INPUTS]++; return 0; }
    if (!e) v = vtx_out(n, nat, 0);
    t_gp_el = el, t_gp_plan = e != 0;
    ok = vtx_convert_fast(n, nat, p, stride, v);
    t_gp_el = 0, t_gp_plan = 0;
    if (!e) {   /* converted in full as the CPU path does; kept for every later draw with the same S */
        memset(&tmp, 0, sizeof tmp);
        tmp.s = t_vk_s, tmp.n = n, tmp.nat = nat, tmp.prim = prim, tmp.frame = s_frame;
        if (!ok || !gp_make(&tmp, el, v, s_vu.nu ? s_vu.nu : n)) tmp.bad = 1, tmp.npal = 0;
        if (!tmp.bad && s_vu.nu && (tmp.remap = (u32 *)malloc((size_t)n * 4u)) != 0) memcpy(tmp.remap, s_vu.at, (size_t)n * 4u);
        if (!tmp.bad && s_vu.nu && !tmp.remap) xb_gpu_pal_free(tmp.gpu), s_gp_bytes -= tmp.bytes, tmp.bad = 1;
        AcquireSRWLockExclusive(&s_gp_lock);
        if ((e = gp_slot(t_vk_s, n, nat, prim, 0)) == 0 && (e = gp_slot(t_vk_s, n, nat, prim, 1)) != 0) *e = tmp, s_gp_new++;
        else if (!tmp.bad) xb_gpu_pal_free(tmp.gpu), free(tmp.remap), s_gp_bytes -= tmp.bytes;
        if (e) tmp = *e;
        ReleaseSRWLockExclusive(&s_gp_lock);
        if (!e) { s_gp_fb[GPF_ROOM]++; return 0; }
        if (tmp.bad) { s_gp_fb[ok ? GPF_INPUTS : GPF_PLAN]++; return 0; }
    } else if (!ok) { s_gp_fb[GPF_PLAN]++; return 0; }
    for (j = 0; j < tmp.npal; j++) {   /* this draw's plan must be the block's: the same palette inputs (S says it is; checked, not assumed) */
        const XbVcEl *x = &el[tmp.k[j]];
        if (x->mode != 2 || !x->reach || x->reach < tmp.tab[j] - 1u) { s_gp_fb[GPF_INPUTS]++; return 0; }
        tbase[j] = total, total += tmp.tab[j];
    }
    if ((tab = (float *)malloc((size_t)total * 16u + 16u)) == 0) xb_stop("d3d_draw", "no memory for a palette's rows", total);
    for (j = 0; j < tmp.npal; j++) {   /* palette input j's rows: xb_vconv_run's mode 0 over the elements, then its absent row */
        XbVcEl x = el[tmp.k[j]];
        x.mode = 0, x.base = x.ibase, x.step = x.isz;
        if (tmp.tab[j] > 1u) xb_vconv_run(&x, 1, tmp.tab[j] - 1u, 0, tab + (size_t)tbase[j] * 4u, s_vx_half, (const float (*)[256])s_vx_byte, vc_slow);
        memcpy(tabrow, x.absent, 16), memcpy(tab + ((size_t)tbase[j] + tmp.tab[j] - 1u) * 4u, tabrow, 16);
    }
    memset(col, 0, sizeof col), memset(tbase + tmp.npal, 0, (32u - tmp.npal) * 4u);
    for (j = 0; j < tmp.npal; j++) col[tmp.k[j]] = j + 1u;
    if (gpal_check() && (*vout = (float *)malloc((size_t)tmp.rows * nat * 16u + 16u)) == 0) xb_stop("d3d_draw", "no memory for the palette check", tmp.rows);
    ok = xb_gpu_pal_fill(tmp.gpu, tab, total, col, tbase, *vout);
    free(tab);
    if (!ok) { free(*vout), *vout = 0, s_gp_fb[GPF_FILL]++; return 0; }
    if (e->frame != s_frame) InterlockedExchange((volatile LONG *)&e->frame, (LONG)s_frame);
    s_gp_draws++, s_gp_verts += n, s_gp_tab += total;
    s_vu.nu = tmp.remap ? tmp.rows : 0, s_vu.at = tmp.remap, t_gp_entry = e;
    return 1;
}

static void gpal_issue(unsigned prim, unsigned n, unsigned nat, const float *v)   /* the draw of a block gpal_try made */
{
    if (s_vu.nu) xb_gpu_draw_indexed(prim, s_vu.nu, nat, v, n, s_vu.at, 0, &t_gp_entry->ib);
    else xb_gpu_draw_kept(prim, n, nat, v, 0);
    xb_gpu_pal_clear(), t_gp_entry = 0;
}
