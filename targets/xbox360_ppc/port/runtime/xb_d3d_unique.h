/* xb_d3d.c, the draws whose rows are made or sent in their own ways (one translation unit with it; here for the 400-line cap) */

/* XB_VTX_UNIQUE for a draw vtx_convert_fast has no plan for (Viva Pinata's packed and exponent-adjusted fetches, XDK 3529): the old loop over the draw's
 * distinct vertices, read from a gather of those alone, and the host index buffer names each entry's row. 0: the caller converts every entry */
static int vtx_unique_old(const XbDecl *d, unsigned n, unsigned nat, u32 p, u32 stride, float *v)
{
    static const unsigned char bytes[64] = {[6] = 4, [7] = 4, [16] = 4, [17] = 4, [25] = 4, [26] = 8, [31] = 4, [32] = 8, [33] = 4, [34] = 8, [35] = 16, [36] = 4, [37] = 8, [38] = 16, [57] = 12};
    const u32 *every = s_vindex;
    if (d != &s_from_fetch || !nat || nat > 32 || !s_lazy.vok || s_lazy.n != n || s_lazy.to != p || s_lazy.stride != stride) return 0;
    for (unsigned k = 0; k < nat; k++) {   /* a read past its own vertex would take the next entry's bytes from the gather */
        u32 size = bytes[(s_from_w1[k] >> 16) & 63u];
        if (!s_from_stream[k] && (!size || size > stride || d->el[k].offset > stride - size)) return 0;
    }
    u32 nu = vu_rows(n, s_lazy.vlo, s_lazy.vhi);
    if (!nu) return 0;
    s_vindex = s_vu.uv, s_lazy.n = nu;
    lazy_gather();
    vtx_convert_old(d, nu, nat, p, stride, v);
    s_vindex = every, s_lazy.n = n;   /* XB_VTX_CHECK gathers every entry again */
    s_vu.nu = nu, s_vu.at = s_vu.ix;
    return 1;
}

/* XB_BEGIN_BYPASS (on by default; =0 they are hashed and kept as any draw's, as before): a BeginVertices draw's vertices are the game's scratch, written
 * again for every draw. Hashing and keeping them cost more than converting them and pushed out meshes that are drawn again */
static __declspec(thread) int s_begin_transient;

static int begin_bypass(unsigned n)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_BEGIN_BYPASS"); on = !(e && e[0] == '0'); }
    return on && s_begin_transient && n <= 4096u;
}

static void begin_draw(unsigned prim, unsigned n, u32 p, u32 stride)
{
    s_begin_transient = 1;
    draw_vertices(prim, n, p, stride);
    s_begin_transient = 0;
}

/* XB_QUAD_INDEX (on by default; =0 each corner's row copied out, as before): a quad list or a triangle fan, which the host does not have, drawn from its
 * own rows by an index list of its triangles. The rows and the list can then be the kept entry's and the span memo's, as any mesh's */
static int quad_index_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_QUAD_INDEX"); on = !(e && e[0] == '0') && xb_draw_fast(); }
    return on;
}

static const u32 *expand_list(int quad, u32 count)
{
    static __declspec(thread) struct { u32 *ix, room, made; } s[2];
    static const unsigned char corner[6] = {0, 1, 2, 0, 2, 3};
    if (count > s[quad].room) {
        s[quad].room = count + count / 2u;
        s[quad].ix = (u32 *)realloc(s[quad].ix, (size_t)s[quad].room * 4u);
        if (!s[quad].ix) xb_stop("d3d_draw", "no memory for a quad or fan index list", count);
    }
    for (u32 i = s[quad].made; i < count; i++) s[quad].ix[i] = quad ? i / 6u * 4u + corner[i % 6u] : i % 3u ? i / 3u + i % 3u : 0u;
    if (count > s[quad].made) s[quad].made = count;
    return s[quad].ix;
}

static void expand_draw(int quad, unsigned n, unsigned nat, const float *v, void **vb, void **ib)
{
    u32 count = quad ? n / 4u * 6u : n > 2u ? (n - 2u) * 3u : 0u;
    size_t row = (size_t)nat * 16u;
    const u32 *list;
    unsigned char *t;
    if (!count) return;
    list = expand_list(quad, count);
    if (quad_index_on()) {
        xb_gpu_draw_indexed(4, n, nat, v, count, list, vb, ib);
        return;
    }
    xb_gpu_span_key(0);   /* the rows sent are not the ones the key names */
    t = (unsigned char *)malloc((size_t)count * row + 16u);
    if (!t) xb_stop("d3d_draw", "no memory for a quad or fan's triangles", n);
    for (u32 i = 0; i < count; i++) memcpy(t + i * row, (const unsigned char *)v + list[i] * row, row);
    xb_gpu_draw(4, count, nat, (const float *)t);
    free(t);
}
