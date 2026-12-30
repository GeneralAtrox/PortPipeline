/* Transient geometry on the immediate context's draw thread. Each buffer is a
 * separate ring, so wrapping the index uploads cannot discard the pending VB.
 * DISCARD renames the backing allocation for in-flight draws. Later writes in
 * that allocation go only to unused bytes. Cached meshes own immutable buffers. */
typedef struct {
    ID3D11Buffer *buffer;
    UINT capacity, used, bind;
    u32 gen;   /* successful discards: a slice of an earlier one is gone */
} GeometryRing;
typedef struct {
    ID3D11Buffer *buffer;
    UINT offset;
    int release, reused;
} GeometrySpan;
static GeometrySpan s_gpal_span;   /* XB_GPU_PAL: the next draw's block, made by xb_gpu_pal_fill (xb_gpu_pal.h) */
static int s_gpal_span_on;
#include "xb_gpu_span.h"   /* XB_SPAN_MEMO: span_find, span_note */

static GeometryRing s_vertex_ring = {0, 16u << 20, 0, D3D11_BIND_VERTEX_BUFFER, 0};
static GeometryRing s_index_ring = {0, 2u << 20, 0, D3D11_BIND_INDEX_BUFFER, 0};

#ifdef XB_VERTEX_UPLOAD
/* Small repeated transient draws can use an earlier slice of the vertex ring.
 * Keep an exact CPU copy, and invalidate every slice when D3D renames the ring. */
#define GEOMETRY_REUSE_BYTES 4096u
static struct {
    UINT size, offset;
    unsigned char bytes[GEOMETRY_REUSE_BYTES];
} s_vertex_upload;
#endif

static int geometry_put(GeometryRing *ring, const void *data, UINT size, GeometrySpan *span)
{
    D3D11_MAPPED_SUBRESOURCE map;
    UINT at = ring->used;
    if (!ring->buffer && ring == &s_vertex_ring && ring_large()) ring->capacity = 32u << 20;   /* XB_RING_LARGE */
    if (!size || size > ring->capacity || !xb_draw_fast()) return 0;
    if (!ring->buffer) {
        D3D11_BUFFER_DESC desc = {0};
        desc.ByteWidth = ring->capacity;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = ring->bind;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(ID3D11Device_CreateBuffer(s_dev, &desc, 0, &ring->buffer))) return 0;
    }
    if (span_find(ring == &s_index_ring, ring->gen, data, size, &span->offset)) {
        span->buffer = ring->buffer;
        span->reused = 1;
        return 1;
    }
#ifdef XB_VERTEX_UPLOAD
    const int vertex = ring == &s_vertex_ring;
    if (vertex && size == s_vertex_upload.size && !memcmp(s_vertex_upload.bytes, data, size)) {
        span->buffer = ring->buffer;
        span->offset = s_vertex_upload.offset;
        span->reused = 1;
        return 1;
    }
#endif
    if (size > ring->capacity - at) at = 0;
    if (FAILED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)ring->buffer, 0,
               at ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD, 0, &map))) return 0;
    if (!at) ring->gen++;
#ifdef XB_VERTEX_UPLOAD
    if (vertex) {
        if (!at) s_vertex_upload.size = 0;
        if (size <= sizeof s_vertex_upload.bytes) {
            memcpy(s_vertex_upload.bytes, data, size);
            data = s_vertex_upload.bytes;
            s_vertex_upload.size = size;
            s_vertex_upload.offset = at;
        }
    }
#endif
    memcpy((unsigned char *)map.pData + at, data, size);
    ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)ring->buffer, 0);
    ring->used = (at + size + 15u) & ~15u;
    span_note(ring == &s_index_ring, ring->gen, data, size, at);
    span->buffer = ring->buffer;
    span->offset = at;
    return 1;
}

static GeometrySpan geometry_upload(GeometryRing *ring, const void *data, UINT size, void **keep)
{
    GeometrySpan span = {0};
    D3D11_BUFFER_DESC desc = {0};
    D3D11_SUBRESOURCE_DATA initial = {data, 0, 0};
    if (keep && *keep) span.buffer = (ID3D11Buffer *)*keep;
    else if (keep || !geometry_put(ring, data, size, &span)) {
        desc.ByteWidth = size;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = ring->bind;
        if (SUCCEEDED(ID3D11Device_CreateBuffer(s_dev, &desc, &initial, &span.buffer))) {
            if (keep) *keep = span.buffer;
            else span.release = 1;
        } else if (keep) geometry_put(ring, data, size, &span);
    }
    return span;
}

static void geometry_done(GeometrySpan span)
{
    if (span.release) ID3D11Buffer_Release(span.buffer);
}


typedef struct {
    ID3D11Buffer *buffer;
    ID3D11ShaderResourceView *view;
    unsigned capacity;
} DrawSrv;

/* Buffers read by a converted shader (patch rows and original export vertex indices). */
static ID3D11ShaderResourceView *draw_srv_upload(DrawSrv *s, DXGI_FORMAT format, unsigned stride, unsigned count, const void *data)
{
    if (count > s->capacity) {
        D3D11_BUFFER_DESC d = {0};
        D3D11_SHADER_RESOURCE_VIEW_DESC v = {0};
        unsigned capacity = 256;
        if ((u64)count * stride > (128u << 20)) xb_stop("d3d_draw", "shader input buffer exceeds 128 MB", count);
        while (capacity < count) capacity *= 2;
        if (s->view) ID3D11ShaderResourceView_Release(s->view);
        if (s->buffer) ID3D11Buffer_Release(s->buffer);
        d.ByteWidth = capacity * stride;
        d.Usage = D3D11_USAGE_DYNAMIC;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        v.Format = format;
        v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        v.Buffer.NumElements = capacity;
        if (FAILED(ID3D11Device_CreateBuffer(s_dev, &d, 0, &s->buffer)) ||
            FAILED(ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)s->buffer, &v, &s->view)))
            xb_stop("d3d_draw", "cannot create a shader input buffer", count);
        s->capacity = capacity;
    }
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)s->buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
        xb_stop("d3d_draw", "cannot map a shader input buffer", count);
    memcpy(m.pData, data, (size_t)stride * count);
    ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)s->buffer, 0);
    return s->view;
}

/* The extra draw constants, bound to b3 of the vertex stage and, for a patch draw, the domain stage. After draw_bind, whose ring_room left the
 * constant ring space for them; with no ring a buffer of their own */
static void draw_words(const u32 words[4], int domain)
{
    static ID3D11Buffer *cb;
    if (s_ring && ring_large() && s_ring_at + 256u <= s_ring_bytes) {
        UINT first = ring_put(words, 16u) / 16u, count = 16u;
        if (first != ~0u / 16u && ring_flush()) {
            ID3D11DeviceContext1_VSSetConstantBuffers1(s_ctx1, 3, 1, &s_ring, &first, &count);
            if (domain) ID3D11DeviceContext1_DSSetConstantBuffers1(s_ctx1, 3, 1, &s_ring, &first, &count);
            return;
        }
    }
    if (!cb) {
        D3D11_BUFFER_DESC d = {0};
        d.ByteWidth = 16;
        d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (FAILED(ID3D11Device_CreateBuffer(s_dev, &d, 0, &cb)))
            xb_stop("d3d_draw", "cannot create the extra draw constant buffer", 0);
    }
    ID3D11DeviceContext_UpdateSubresource(s_ctx, (ID3D11Resource *)cb, 0, 0, words, 0, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(s_ctx, 3, 1, &cb);
    if (domain) ID3D11DeviceContext_DSSetConstantBuffers(s_ctx, 3, 1, &cb);
}

static GeometrySpan draw_vertex_geometry(HostShader *vs, unsigned nattr, unsigned nrows, const float *vdata, void **keep)
{
    if (!vs->layout || vs->layout_n != nattr) {
        D3D11_INPUT_ELEMENT_DESC el[32];
        unsigned i;
        if (nattr > 32) xb_stop("d3d_draw", "more than 32 vertex attributes", nattr);
        for (i = 0; i < nattr; i++) {
            el[i].SemanticName = "ATTR";
            el[i].SemanticIndex = i;
            el[i].Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            el[i].InputSlot = 0;
            el[i].AlignedByteOffset = i * 16;
            el[i].InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;
            el[i].InstanceDataStepRate = 0;
        }
        if (vs->layout) ID3D11InputLayout_Release(vs->layout);
        if (FAILED(ID3D11Device_CreateInputLayout(s_dev, el, nattr, vs->vs_bytes, vs->vs_len, &vs->layout)))
            xb_stop("d3d_draw", "input layout does not match the vertex shader", s_vs_addr);
        vs->layout_n = nattr;
    }
    if (s_gpal_span_on) { s_gpal_span_on = 0; return s_gpal_span; }
    int upload = !keep || !*keep;
    GeometrySpan span = geometry_upload(&s_vertex_ring, vdata, nattr * 16u * nrows, keep);
    if (upload && !span.reused) s_up_verts += nrows;
    return span;
}
