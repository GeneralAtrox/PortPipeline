/* xb_gpu.c, XB_GPU_PAL (on by default; xb_d3d_gpal.h decides which draws): a skinned draw's rows made on the host GPU (one translation unit with xb_gpu.c).
 * A draw's rows that do not change with its bone palette (every input but the palette inputs) are kept in a buffer of their own, made once from the
 * CPU conversion's rows; with them a table, for each row and palette input, of the palette row it reads (the index the CPU computes, or the input's
 * absent row). Each draw then sends only the palette inputs' rows (the CPU conversion's own decode of each palette element the draw can reach, a few
 * kilobytes) and one compute shader copies, for every row and input, 16 bytes from the kept rows or from the palette rows into a vertex ring the draw
 * reads. The shader only moves 32-bit words (raw buffer loads and stores, no float operation), so the vertex buffer holds byte for byte what the CPU
 * path would have uploaded. XB_GPU_PAL_CHECK=1 reads every made block back for XB_VTX_CHECK. The shader is compiled before play (shaders_precreate_start) */
typedef struct {
    ID3D11Buffer *rows, *ix;
    ID3D11ShaderResourceView *rows_v, *ix_v;
    unsigned nrows, nat, npal;
} GpalStatic;

static ID3D11ComputeShader *s_gpal_cs;
static ID3D11Buffer *s_gpal_cb, *s_gpal_ring, *s_gpal_tab, *s_gpal_stage;
static ID3D11UnorderedAccessView *s_gpal_uav;
static ID3D11ShaderResourceView *s_gpal_tab_v;
static UINT s_gpal_used, s_gpal_tab_cap, s_gpal_stage_cap;
#define GPAL_RING (64u << 20)

static const char *const gpal_src =
    "cbuffer P : register(b0) { uint nat, nrows, npal, obase; uint4 col[8]; uint4 tb[8]; };\n"
    "ByteAddressBuffer st : register(t0); ByteAddressBuffer ix : register(t1); ByteAddressBuffer pal : register(t2);\n"
    "RWByteAddressBuffer o : register(u0);\n"
    "[numthreads(64, 1, 1)] void main(uint3 d : SV_DispatchThreadID) {\n"
    "  uint t = d.x; if (t >= nat * nrows) return;\n"
    "  uint r = t / nat, c = t - r * nat, j = col[c >> 2][c & 3];\n"
    "  uint4 v;\n"
    "  if (j == 0) v = st.Load4(t * 16);\n"
    "  else { j -= 1; v = pal.Load4((tb[j >> 2][j & 3] + ix.Load((r * npal + j) * 4)) * 16); }\n"
    "  o.Store4(obase + t * 16, v);\n"
    "}\n";

static ID3D11ShaderResourceView *gpal_raw_view(ID3D11Buffer *b, UINT bytes)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC v;
    ID3D11ShaderResourceView *view = 0;
    memset(&v, 0, sizeof v);
    v.Format = DXGI_FORMAT_R32_TYPELESS, v.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    v.BufferEx.NumElements = bytes / 4u, v.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    if (FAILED(ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)b, &v, &view))) return 0;
    return view;
}

static ID3D11Buffer *gpal_buffer(UINT bytes, D3D11_USAGE usage, UINT bind, UINT misc, const void *data)
{
    D3D11_BUFFER_DESC d;
    D3D11_SUBRESOURCE_DATA init = {data, 0, 0};
    ID3D11Buffer *b = 0;
    memset(&d, 0, sizeof d);
    d.ByteWidth = bytes, d.Usage = usage, d.BindFlags = bind, d.MiscFlags = misc;
    d.CPUAccessFlags = usage == D3D11_USAGE_DYNAMIC ? D3D11_CPU_ACCESS_WRITE : usage == D3D11_USAGE_STAGING ? D3D11_CPU_ACCESS_READ : 0;
    if (FAILED(ID3D11Device_CreateBuffer(s_dev, &d, data ? &init : 0, &b))) return 0;
    return b;
}

static void gpal_make_cs(void)   /* before play, with the switch on: the shader, its constants and the ring */
{
    static int made;
    ID3DBlob *code;
    D3D11_UNORDERED_ACCESS_VIEW_DESC u;
    if (made++ || !xb_gpu_pal_on()) return;
    code = compile(gpal_src, "cs_5_0", "palette fill compute shader");
    if (FAILED(ID3D11Device_CreateComputeShader(s_dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), 0, &s_gpal_cs))) s_gpal_cs = 0;
    ID3D10Blob_Release(code);
    s_gpal_cb = gpal_buffer(272u, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0);
    s_gpal_ring = gpal_buffer(GPAL_RING, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_UNORDERED_ACCESS, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0);
    memset(&u, 0, sizeof u);
    u.Format = DXGI_FORMAT_R32_TYPELESS, u.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, u.Buffer.NumElements = GPAL_RING / 4u, u.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    if (!s_gpal_ring || FAILED(ID3D11Device_CreateUnorderedAccessView(s_dev, (ID3D11Resource *)s_gpal_ring, &u, &s_gpal_uav))) s_gpal_uav = 0;
    if (!s_gpal_cs || !s_gpal_cb || !s_gpal_uav) {
        port_log("gpu palette (XB_GPU_PAL): the compute shader or its ring could not be made; every draw keeps the CPU path\n");
        s_gpal_cs = 0;
    } else port_log("gpu palette (XB_GPU_PAL): compute shader and %u MB vertex ring made before play\n", GPAL_RING >> 20);
}

void *xb_gpu_pal_make(const float *rows, unsigned nrows, unsigned nat, const u32 *ix, unsigned npal)
{
    GpalStatic *g;
    UINT rb = nrows * nat * 16u, ib = nrows * npal * 4u;
    gpu_init();
    if (!s_gpal_cs || !rb || !ib || (g = (GpalStatic *)calloc(1, sizeof *g)) == 0) return 0;
    g->rows = gpal_buffer(rb, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, rows);
    g->ix = gpal_buffer(ib, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, ix);
    g->rows_v = g->rows ? gpal_raw_view(g->rows, rb) : 0, g->ix_v = g->ix ? gpal_raw_view(g->ix, ib) : 0;
    g->nrows = nrows, g->nat = nat, g->npal = npal;
    if (!g->rows_v || !g->ix_v) { xb_gpu_pal_free(g); return 0; }
    return g;
}

void xb_gpu_pal_free(void *h)
{
    GpalStatic *g = (GpalStatic *)h;
    if (!g) return;
    if (g->rows_v) ID3D11ShaderResourceView_Release(g->rows_v);
    if (g->ix_v) ID3D11ShaderResourceView_Release(g->ix_v);
    if (g->rows) ID3D11Buffer_Release(g->rows);
    if (g->ix) ID3D11Buffer_Release(g->ix);
    free(g);
}

void xb_gpu_pal_clear(void) { s_gpal_span_on = 0; }

/* The draw's block in the ring: kept rows and tab (tab_rows rows of 16 bytes, palette input j's from tbase[j]); col[c] is j + 1 for a palette input's
 * column, 0 for a kept one. The next draw_vertex_geometry takes the block. readback (XB_GPU_PAL_CHECK): the block's bytes. 0: not made (CPU path) */
int xb_gpu_pal_fill(void *h, const float *tab, unsigned tab_rows, const u32 *col, const u32 *tbase, float *readback)
{
    GpalStatic *g = (GpalStatic *)h;
    UINT bytes = g->nrows * g->nat * 16u, items = g->nrows * g->nat, at, tb = tab_rows * 16u, z = 0;
    u32 cb[68];
    D3D11_MAPPED_SUBRESOURCE m;
    ID3D11ShaderResourceView *srv[3], *none[3] = {0, 0, 0};
    ID3D11UnorderedAccessView *nouav = 0;
    ID3D11Buffer *nobuf = 0;
    if (!s_gpal_cs || bytes > GPAL_RING / 2u || (items + 63u) / 64u > 65535u || !tab_rows) return 0;
    if (tb > s_gpal_tab_cap) {
        UINT cap = 65536u;
        while (cap < tb) cap *= 2u;
        if (s_gpal_tab_v) ID3D11ShaderResourceView_Release(s_gpal_tab_v), s_gpal_tab_v = 0;
        if (s_gpal_tab) ID3D11Buffer_Release(s_gpal_tab);
        s_gpal_tab = gpal_buffer(cap, D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0);
        s_gpal_tab_v = s_gpal_tab ? gpal_raw_view(s_gpal_tab, cap) : 0;
        s_gpal_tab_cap = s_gpal_tab_v ? cap : 0;
        if (!s_gpal_tab_v) return 0;
    }
    if (FAILED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)s_gpal_tab, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return 0;
    memcpy(m.pData, tab, tb);
    ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)s_gpal_tab, 0);
    at = s_gpal_used;
    if (bytes > GPAL_RING - at) at = 0;
    s_gpal_used = (at + bytes + 255u) & ~255u;
    memset(cb, 0, sizeof cb);
    cb[0] = g->nat, cb[1] = g->nrows, cb[2] = g->npal, cb[3] = at;
    memcpy(cb + 4, col, 32u * 4u), memcpy(cb + 36, tbase, 32u * 4u);
    ID3D11DeviceContext_UpdateSubresource(s_ctx, (ID3D11Resource *)s_gpal_cb, 0, 0, cb, 0, 0);
    if (s_sf.vb == s_gpal_ring || !s_sf.valid) {   /* the ring may still be the input of the last draw: unbound before it is written */
        ID3D11DeviceContext_IASetVertexBuffers(s_ctx, 0, 1, &nobuf, &z, &z);
        s_sf.vb = 0;
    }
    srv[0] = g->rows_v, srv[1] = g->ix_v, srv[2] = s_gpal_tab_v;
    ID3D11DeviceContext_CSSetShader(s_ctx, s_gpal_cs, 0, 0);
    ID3D11DeviceContext_CSSetConstantBuffers(s_ctx, 0, 1, &s_gpal_cb);
    ID3D11DeviceContext_CSSetShaderResources(s_ctx, 0, 3, srv);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(s_ctx, 0, 1, &s_gpal_uav, 0);
    ID3D11DeviceContext_Dispatch(s_ctx, (items + 63u) / 64u, 1, 1);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(s_ctx, 0, 1, &nouav, 0);
    ID3D11DeviceContext_CSSetShaderResources(s_ctx, 0, 3, none);
    if (readback) {
        D3D11_BOX box = {at, 0, 0, at + bytes, 1, 1};
        if (bytes > s_gpal_stage_cap) {
            if (s_gpal_stage) ID3D11Buffer_Release(s_gpal_stage);
            s_gpal_stage = gpal_buffer(bytes, D3D11_USAGE_STAGING, 0, 0, 0);
            s_gpal_stage_cap = s_gpal_stage ? bytes : 0;
            if (!s_gpal_stage) xb_stop("d3d_draw", "no staging buffer for the palette check", bytes);
        }
        ID3D11DeviceContext_CopySubresourceRegion(s_ctx, (ID3D11Resource *)s_gpal_stage, 0, 0, 0, 0, (ID3D11Resource *)s_gpal_ring, 0, &box);
        if (FAILED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)s_gpal_stage, 0, D3D11_MAP_READ, 0, &m))) xb_stop("d3d_draw", "cannot read the palette check back", bytes);
        memcpy(readback, m.pData, bytes);
        ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)s_gpal_stage, 0);
    }
    s_gpal_span.buffer = s_gpal_ring, s_gpal_span.offset = at, s_gpal_span.release = 0, s_gpal_span.reused = 0, s_gpal_span_on = 1;
    return 1;
}
