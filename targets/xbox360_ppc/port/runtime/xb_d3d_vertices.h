/* Vertex submission entries in xb_d3d.c. check_indexed has already
 * validated the guest span. For ordinary 16-bit indices, swap eight at
 * once, widen before adding the base and accumulate the unbased bounds.
 * Restart strips, wide indices and the tail keep the scalar path. */
#include <emmintrin.h>
static unsigned gather_u16(u32 at, u32 n, u32 base, u32 *out, u32 *lo, u32 *top)
{
    __m128i add = _mm_set1_epi32((int)base), zero = _mm_setzero_si128();
    __m128i sign = _mm_set1_epi16(-32768);
    __m128i low = _mm_set1_epi16(32767), high = sign;
    u16 minima[8], maxima[8];
    u32 i;
    for (i = 0; i < (n & ~7u); i += 8) {
        __m128i b = _mm_loadu_si128((const __m128i *)(tc_base + (at + 2u * i)));
        __m128i x = _mm_or_si128(_mm_slli_epi16(b, 8), _mm_srli_epi16(b, 8));
        __m128i biased = _mm_xor_si128(x, sign);
        low = _mm_min_epi16(low, biased);
        high = _mm_max_epi16(high, biased);
        _mm_storeu_si128((__m128i *)(out + i), _mm_add_epi32(_mm_unpacklo_epi16(x, zero), add));
        _mm_storeu_si128((__m128i *)(out + i + 4), _mm_add_epi32(_mm_unpackhi_epi16(x, zero), add));
    }
    _mm_storeu_si128((__m128i *)minima, _mm_xor_si128(low, sign));
    _mm_storeu_si128((__m128i *)maxima, _mm_xor_si128(high, sign));
    for (unsigned j = 0; j < 8; ++j) {
        if (minima[j] < *lo) *lo = minima[j];
        if (maxima[j] > *top) *top = maxima[j];
    }
    return i;
}

static int entry_vertices(u32 target, const TcArgs *a, u64 *r3)
{
    switch (target) {
    case 0x821d0e58: {   /* BeginVertices(device, primitive type, vertex count, stride): first stop 82256c90 in the UI library, the body of DrawVerticesUP (821d12f0 calls
                          * it and copies). Answers where the game writes the vertices; a zero answer is out of memory (0x8007000e). The draw happens at 821d0e48 */
        static __declspec(thread) u32 room;   /* with s_begin_data, each thread's own */
        u32 need = (u32)a->r[2] * (u32)a->r[3];
        if (need > room) {
            room = need * 2 < 0x10000u ? 0x10000u : need * 2;
            s_begin_data = xb_alloc(room);
        }
        s_begin_prim = (unsigned)a->r[1];
        s_begin_n = (unsigned)a->r[2];
        s_begin_stride = (unsigned)a->r[3];
        *r3 = s_begin_data;
        return 1;
    }
    case 0x829fc210: {   /* Too Human's BeginVertices(device, primitive type, vertex count, stride), outside the main library range: first stop 829a6240,
                          * (8, 3, 8), the rectangle list of a full-screen pass. The caller copies 24 bytes of vertices into the answer and ends the
                          * vertices itself (it puts back the command buffer pointer from device +0x3484) with no EndVertices call, so the draw waits
                          * for the next Direct3D or state call (xb_lib_entry), the first point the vertices are surely written. Zero is out of memory */
        static __declspec(thread) u32 room;   /* with s_begin_data, each thread's own */
        u32 need = (u32)a->r[2] * (u32)a->r[3];
        if (need > room) {
            room = need * 2 < 0x10000u ? 0x10000u : need * 2;
            s_begin_data = xb_alloc(room);
        }
        s_begin_prim = (unsigned)a->r[1];
        s_begin_n = (unsigned)a->r[2];
        s_begin_stride = (unsigned)a->r[3];
        s_begin_decl = rd32((u32)a->r[0] + 0x2e2cu);   /* set inline just before (829a62cc) and cleared before the draw is made */
        s_begin_pending = 1; wr32((u32)a->r[0] + 0x3484u, rd32((u32)a->r[0] + 0x30u));   /* the ring position the caller puts back at +0x30 (829a6240): 0 left it at 0, and 82744270's flush wrote at 4 */
        *r3 = s_begin_data;
        return 1;
    }
    case 0x829fc6f0: {   /* Too Human's BeginIndexedVertices(device, primitive type, base vertex, vertex count, index count, 1, stride, u16 ** indices, and on
                          * the stack void ** vertices), linked between BeginVertices and DrawVertices: first stop 829b0650 under 8298aea8 in the level load,
                          * (4, 0, 8, 0x24, 1, 0xc), a box of 8 corners and 12 triangles. The body flushes the dirty constants (82747d80) and reserves both in
                          * the command buffer for a DRAW_INDX of 16-bit indices; the caller copies 0x60 bytes of vertices and 0x48 of indices and ends it
                          * inline (+0x3484 into +0x30) as 829fc210's caller does, so the draw waits the same way. Zero is success */
        static __declspec(thread) u32 room;
        u32 st = (u32)a->r[6], nv = (u32)a->r[3], ni = (u32)a->r[4], need = nv * st + ni * 2u + 4u;
        if ((st & 3u) || !st || nv > 0x10000u || ni > 0x100000u) xb_stop("d3d_draw", "BeginIndexedVertices with a stride not of words or past its limits", st);
        if (need > room) {
            room = need * 2 < 0x10000u ? 0x10000u : need * 2;
            s_begin_data = xb_alloc(room);
        }
        s_begin_prim = (unsigned)a->r[1];
        s_begin_n = nv;
        s_begin_stride = st;
        s_begin_index = (s_begin_data + nv * st + 3u) & ~3u;
        s_begin_icount = ni;
        s_begin_decl = rd32((u32)a->r[0] + 0x2e2cu);
        s_begin_pending = 1; wr32((u32)a->r[0] + 0x3484u, rd32((u32)a->r[0] + 0x30u));
        wr32((u32)a->r[7], s_begin_index);
        wr32((u32)a->s[0], s_begin_data);
        *r3 = 0;
        return 1;
    }
    case 0x821d0e48:     /* EndVertices(device): the pair of 821d0e58 */
        begin_draw(s_begin_prim, s_begin_n, s_begin_data, s_begin_stride);
        *r3 = 0;
        return 1;
    case 0x821d12f0: {   /* DrawVerticesUP(device, primitive type, vertex count, vertex data, stride): first stop, 82093a98 after the shaders are
                          * bound, r4 8 (the rectangle list), r5 3, r6 a pointer into the guest stack to three float2 vertices, r7 8. */
        draw_vertices((u32)a->r[1], (u32)a->r[2], (u32)a->r[3], (u32)a->r[4]);
        *r3 = 0;
        return 1;
    }
    case 0x821d18f0: {   /* DrawVertices(device, primitive type, first vertex, vertex count): first stop, 82093758 under 8209e9c0, r4 8 (the rectangle list), r5 0, r6 3.
                          * The vertices come from stream 0, the buffer the game locked and filled */
        u32 b = s_stream[0].buffer, stride = s_stream[0].stride ? s_stream[0].stride : fetch_stride();
        if (!b) xb_stop("d3d_draw", "a draw from a stream with no buffer", 0);
        s_vfirst = (u32)a->r[2];
        u32 vsize;
        draw_vertices((u32)a->r[1], (u32)a->r[3], stream0_at(b, &vsize, stride) + (u32)a->r[2] * stride, stride);
        s_vfirst = 0;
        *r3 = 0;
        return 1;
    }
    case 0x829fcfc0: {   /* Too Human's DrawIndexedVertices(device, primitive type, base vertex, start index, index count), linked after DrawVertices: first stop
                          * 82999c98 on the worker 829a6758 while it records a command buffer, a triangle list. The body reads the index buffer SetIndices bound
                          * (device +0x3094): its data at +0x18, 32-bit indices when the header's top bit is set, and writes DRAW_INDX (0xc0032201). The host
                          * gathers the indexed vertices of stream 0 into one guest block and draws them as DrawVertices does */
        static u32 gather, room, *index, index_room; LONG64 t0;   /* t0: XB_SAMPLE's step times */
        u32 b = s_stream[0].buffer, ib = s_indices, prim = (u32)a->r[1], base = (u32)a->r[2], first = (u32)a->r[3], n = (u32)a->r[4];
        u32 stride = s_stream[0].stride ? s_stream[0].stride : fetch_stride(), vb, vsize, data, wide, i, k;
        int calculated_fetches = 0;
#ifdef XB_D3D_HEADERS_2417
        const XbShader *vs = xb_shader_find(s_vs_container);
        calculated_fetches = vs && vs->fetch_divisor;
#endif
        if (!b || !ib) xb_stop("d3d_draw", "an indexed draw with no vertex or index buffer", ib);
        if (!stride && !made_shaders_converted()) { *r3 = 0; return 1; }   /* a made shader with no converted copy (f15a4638 at frame 634): skipped, as draw_vertices does */
        if (!stride) xb_stop("d3d_draw", "an indexed draw with no stride on its stream or in its shader's fetch", s_vs_container);
        data = rd32(ib + HDR_BUF_DATA) & ~3u, wide = rd32(ib) >> 31;
        if (xb_gpu_draw_nothing()) { *r3 = 0; return 1; }   /* no pixel shader, z off: before its indices and vertices are read */
        vb = stream0_at(b, &vsize, stride);
        if (!calculated_fetches && fdraw_try(prim, base, first, n, data, wide, stride, vb)) { *r3 = 0; return 1; }   /* XB_DRAW_CACHE */
        t0 = PART_START(PART_CHECK), k = check_indexed(b, ib, first, n, base, calculated_fetches ? 0 : stride, wide, data, vb, vsize, prim), PART_END(PART_CHECK, t0);   if (!k) { *r3 = 0; return 1; }
        if ((stride & 3) || (!calculated_fetches && n * stride > 0x1000000u))
            xb_stop("d3d_draw", "an indexed draw past 16 MB or with a stride not of words", n << 8 | stride);
        if (!calculated_fetches && n * stride > room) {   /* at least doubled: each one outgrown stays in xb_alloc's memory for good, so 64 KB steps left a trail of them */
            u32 want = (n * stride + 0xffffu) & ~0xffffu;
            room = want > 2u * room ? want : 2u * room;
            gather = xb_alloc(room);
        }
        if (n > index_room) {
            index_room = (n + 0xfffu) & ~0xfffu;
            index = (u32 *)realloc(index, index_room * sizeof *index);
        }
        t0 = PART_START(PART_GATHER);
        if (calculated_fetches || xb_draw_fast()) {   /* the indices only; the vertices when they must be converted (xb_d3d_vtx.h s_lazy) */
            u32 lo = ~0u, top = 0, isz = wide ? 4u : 2u;
            i = !wide && !s_strip.active && n >= 32 ? gather_u16(data + first * isz, n, base, index, &lo, &top) : 0;
            for (; i < n; i++) {
                u32 idx = draw_index_at(data + first * isz, i, wide);
                if (s_strip.active && idx == s_strip.cut) idx = s_strip.first;
                index[i] = base + idx;   /* the other streams' vertex (stream_vertex) */
                if (idx < lo) lo = idx;
                if (idx > top) top = idx;
            }
            s_vindex = index;
            if (!calculated_fetches) {
                fdraw_arm((top + 1u) * stride);
                s_lazy.vb = vb, s_lazy.stride = stride, s_lazy.n = n, s_lazy.to = gather, s_lazy.hash = 0;
                s_lazy.base = base, s_lazy.vlo = base + lo, s_lazy.vhi = base + top, s_lazy.vok = !vtx_old() && n && base + top >= base;   /* no index wraps past 2^32 */
                if (n && top - lo < 4u * n)   /* the new path's vx_span hashes every index byte (vc_span left the first index out of a 3-index draw) */
                    s_lazy.hash = vtx_old() ? vc_mix(vc_mix(vc_span(data + first * isz, n * isz), vc_span(vb + (base + lo) * stride, (top - lo + 1u) * stride)), (unsigned long long)lo << 32 | isz) | 1u
                                            : vc_mix(vc_mix(vx_span(data + first * isz, n * isz), vx_span(vb + (base + lo) * stride, (top - lo + 1u) * stride)), (unsigned long long)lo << 32 | isz) | 1u;
                else lazy_gather();
            }
        } else {
            for (i = 0; i < n; i++) {
                u32 idx = draw_index_at(data + first * (wide ? 4u : 2u), i, wide);
                if (s_strip.active && idx == s_strip.cut) idx = s_strip.first;
                for (k = 0; k < stride; k += 4) wr32(gather + i * stride + k, rd32(vb + (base + idx) * stride + k));
                index[i] = base + idx;   /* the other streams' vertex (stream_vertex) */
            }
            s_vindex = index;
        }
        PART_END(PART_GATHER, t0);
        draw_vertices(prim, n, gather, stride), fdraw_done();
        s_vindex = 0, s_lazy.n = 0, s_lazy.hash = 0, s_lazy.vok = 0, s_strip.active = 0;
        *r3 = 0;
        return 1;
    }
    }
    return 0;
}
