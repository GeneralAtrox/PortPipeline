/* XDK 3529. The vertex program selects a row before its first VFETCH.
 * Keep the original index for SV_VertexID and repeat the converted mesh
 * for each corner. Reindexing the mesh alone would collapse every quad. */
static void draw_grid(const XbShader *vs, const TcArgs *a)
{
    const u32 b = s_stream[0].buffer, ib = s_indices, stride = s_stream[0].stride;
    const u32 prim = (u32)a->r[1], base = (u32)a->r[2], first = (u32)a->r[3], n = (u32)a->r[4];
    const unsigned nat = vs->n_inputs;
    u32 vsize;
    if (!n || xb_gpu_draw_nothing()) return;
    if (!b || !ib || !stride || n > 0x400000u || (prim == 13 && n % 4))
        xb_stop("d3d_draw", "invalid vertex grid buffers or index count", n);
    const u32 data = rd32(ib + HDR_BUF_DATA) & ~3u, wide = rd32(ib) >> 31;
    const u32 vb = stream0_at(b, &vsize, stride);
    if (!check_indexed(b, ib, first, n, base, 0, wide, data, vb, vsize, prim)) return;
    const XbDecl *d = draw_decl(vs, vb, stride);
    for (unsigned k = 0; k < nat; k++)
        if (d != &s_from_fetch || s_from_stream[k] || s_from_index[k])
            xb_stop("d3d_draw", "vertex grid requires a single mesh stream", k);
    textures_for_draw(vs);
    draw_constants(vs);
    const float *c = xb_gpu_constants(0) + 4u * ((vs->fetch_divisor & 0xffffu) - 1u);
    const float size = c[vs->fetch_quotient];
    if (!(size >= 1 && size <= (float)(vsize / stride)) || size != floorf(size))
        xb_stop("d3d_draw", "vertex grid width outside stream", vb);
    const unsigned width = (unsigned)size;
    const u32 start = data + first * (wide ? 4u : 2u);
    unsigned rows = width, count = prim == 13 ? n / 4 * 6 : n;
    u32 *idx = (u32 *)malloc(sizeof *idx * count);
    if (!idx) xb_stop("d3d_draw", "vertex grid index allocation", count);
    for (unsigned i = 0, j = 0; i < n; ++i) {
        u32 id = base + draw_index_at(start, i, wide);
        if (id >= 0x1000000u || (!vs->fetch_quotient && id / width >= 2))
            xb_stop("d3d_draw", "vertex grid index out of range", id);
        if (id >= rows) rows = id + 1;
        if (prim == 13 && i % 4 == 3) {
            idx[j] = idx[j - 3], idx[j + 1] = idx[j - 1];
            j += 2;
        }
        idx[j++] = id;
    }
    if ((u64)rows * nat * 16 > (128u << 20))
        xb_stop("d3d_draw", "vertex grid exceeds 128 MB", rows);
    for (unsigned i = 0; vs->fetch_quotient && i < rows; i += width) {
        unsigned end = rows - i < width ? rows : i + width;
        if (floorf(i * c[1] + c[3]) != (float)(i / width) ||
            floorf((end - 1) * c[1] + c[3]) != (float)(i / width))
            xb_stop("d3d_draw", "vertex grid constants disagree on row width", width);
    }
    void **keep = NULL, **unused = NULL;
    unsigned nu;
    const u32 *ix;
    u64 key = vcache_key_fast(d, width, nat, vb, stride);
    if (key) key = vc_mix(vc_mix(key, 0x67726964u), rows) | 1;
    float *v = key ? vcache_find(key, rows, nat, &keep, &unused, &nu, &ix) : NULL;
    int kept = v != NULL;
    if (!v) {
        v = vtx_out(rows, nat, key != 0);
        vtx_convert_old(d, width, nat, vb, stride, v);
        for (unsigned i = width; i < rows; i += width)
            memcpy(v + (size_t)i * nat * 4, v, (size_t)min(width, rows - i) * nat * 16);
        kept = key && vcache_keep(key, rows, nat, v, 0, NULL);
    }
    s_part_draws++, s_part_verts += rows;
    mark_draw();
    xb_gpu_draw_indexed(prim == 13 ? 4 : prim, rows, nat, v, count, idx, keep, NULL);
    if (!kept) vtx_out_done(v);
    free(idx);
    stage_dump("after_draw", s_target[0], 0);
}
