/* GX XF direct to the existing TEV pixel shaders. Only take this path
 * when no consumer needs a CPU copy. See gc_gx_d3d.c and gc_gx_xf.c. */
#if defined(GC_GPU_REPLAY) && !defined(GC_XF_TEST)
#include "gc_gx.h" /* standalone replay always uses the CPU oracle */
#else
#define COBJMACROS
#include <windows.h>
struct ID3D10Effect;
#include <d3dcompiler.h>
#include <stddef.h>
#include <string.h>
#include "gc_gx_xf_gpu.h"
#include "gc_gx_display.h"
#include "gc_gx_xf_shader.h"

int gx_xf_gpu = 1;
static ID3D11VertexShader *s_shader;
static ID3D11InputLayout *s_layout;
static ID3D11Buffer *s_data, *s_switch[2]; /* the projection switch: native, display */
static ID3D11ShaderResourceView *s_table;

/* GxIn without the tangent vectors, which gx_xf_supported leaves to the CPU, and with the draw's record */
typedef struct XfVertex {
    f32 pos[3], nrm[3], tex[8][2];
    u8 rest[20]; /* GxIn from col to its end */
    u32 draw;
} XfVertex;
#define REST offsetof(GxIn, col)

/* One dynamic buffer holds the vertices, the indices and the XF table, so a group of draws needs one map. Each part
 * fills up on its own. When one is full everything pending is drawn, display pass included, and all start again. */
#define VERTICES 131072u
#define INDICES 262144u
#define INDEX_BYTES (VERTICES * (UINT)sizeof(XfVertex))
#define TABLE_BYTES (INDEX_BYTES + INDICES * (UINT)sizeof(u32))
static u8 *s_mapped;
static int s_fresh; /* the next map discards */
static u32 s_vertex, s_index, s_vertices, s_indices; /* the pending group's start and size */
static D3D11_VIEWPORT s_view;
static D3D11_RECT s_box;

#define UV(i) (offsetof(XfVertex, tex) + 8 * (i))
#define PACKED(field) (offsetof(XfVertex, rest) + offsetof(GxIn, field) - REST)
#define ELEMENT(name, i, fmt, field) {name, i, DXGI_FORMAT_##fmt, 0, (UINT)(field), D3D11_INPUT_PER_VERTEX_DATA, 0}
static const D3D11_INPUT_ELEMENT_DESC elements[] = {
    ELEMENT("POSITION", 0, R32G32B32_FLOAT, offsetof(XfVertex, pos)),
    ELEMENT("NORMAL", 0, R32G32B32_FLOAT, offsetof(XfVertex, nrm)),
    ELEMENT("TEXCOORD", 0, R32G32_FLOAT, UV(0)), ELEMENT("TEXCOORD", 1, R32G32_FLOAT, UV(1)),
    ELEMENT("TEXCOORD", 2, R32G32_FLOAT, UV(2)), ELEMENT("TEXCOORD", 3, R32G32_FLOAT, UV(3)),
    ELEMENT("TEXCOORD", 4, R32G32_FLOAT, UV(4)), ELEMENT("TEXCOORD", 5, R32G32_FLOAT, UV(5)),
    ELEMENT("TEXCOORD", 6, R32G32_FLOAT, UV(6)), ELEMENT("TEXCOORD", 7, R32G32_FLOAT, UV(7)),
    ELEMENT("COLOR", 0, R8G8B8A8_UINT, PACKED(col[0])), ELEMENT("COLOR", 1, R8G8B8A8_UINT, PACKED(col[1])),
    ELEMENT("BLENDINDICES", 0, R8G8B8A8_UINT, PACKED(pnmtx)), ELEMENT("BLENDINDICES", 1, R8G8B8A8_UINT, PACKED(texmtx[3])),
    ELEMENT("BLENDINDICES", 2, R8G8B8A8_UINT, PACKED(texmtx[7])),
    ELEMENT("BLENDINDICES", 3, R32_UINT, offsetof(XfVertex, draw))
};
#undef ELEMENT
#undef PACKED
#undef UV

static void unmap(void)
{
    if (s_mapped) ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)s_data, 0);
    s_mapped = NULL;
}

static void rewind_buffer(void)
{
    s_vertex = s_index = s_vertices = s_indices = 0;
    s_fresh = 1;
    gx_xf_table_reset();
}

void gx_xf_drop(void)
{
    unmap(); /* a group that was never committed */
    if (s_data) gx_submit_invalidate(); /* pending display draws read the buffer */
    for (u32 i = 0; i < 2; i++) {
        if (s_switch[i]) ID3D11Buffer_Release(s_switch[i]);
        s_switch[i] = NULL;
    }
    if (s_shader) ID3D11VertexShader_Release(s_shader);
    if (s_layout) ID3D11InputLayout_Release(s_layout);
    if (s_table) ID3D11ShaderResourceView_Release(s_table);
    if (s_data) ID3D11Buffer_Release(s_data);
    s_shader = NULL, s_layout = NULL, s_table = NULL, s_data = NULL;
}

static int buffers(void)
{
    /* Appending to a buffer that a shader reads as a resource needs the
     * 11.1 runtime's option. Without it the caller stays on CPU XF. */
    D3D11_FEATURE_DATA_D3D11_OPTIONS o = {0};
    if (FAILED(ID3D11Device_CheckFeatureSupport(g_gfx.dev, D3D11_FEATURE_D3D11_OPTIONS, &o, sizeof o)) ||
        !o.MapNoOverwriteOnDynamicBufferSRV) return 0;
    D3D11_BUFFER_DESC d = {0};
    d.ByteWidth = TABLE_BYTES + GX_XF_ROWS * 16u, d.Usage = D3D11_USAGE_DYNAMIC, d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    d.BindFlags = D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(ID3D11Device_CreateBuffer(g_gfx.dev, &d, NULL, &s_data))) return 0;
    D3D11_SHADER_RESOURCE_VIEW_DESC v = {0};
    v.Format = DXGI_FORMAT_R32G32B32A32_UINT, v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    v.Buffer.FirstElement = TABLE_BYTES / 16u, v.Buffer.NumElements = GX_XF_ROWS;
    if (FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)s_data, &v, &s_table))) return 0;
    for (u32 i = 0; i < 2; i++) {
        const u32 on[4] = {i};
        D3D11_BUFFER_DESC c = {sizeof on, D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        D3D11_SUBRESOURCE_DATA data = {on, 0, 0};
        if (FAILED(ID3D11Device_CreateBuffer(g_gfx.dev, &c, &data, &s_switch[i]))) return 0;
    }
    rewind_buffer();
    return 1;
}

static int init(void)
{
    ID3D10Blob *code = NULL, *err = NULL;
    D3D11_FEATURE_DATA_DOUBLES fp64 = {0};
    const D3D_SHADER_MACRO wide[] = {{"XF_FP64", "1"}, {NULL, NULL}};
    int doubles = SUCCEEDED(ID3D11Device_CheckFeatureSupport(g_gfx.dev, D3D11_FEATURE_DOUBLES, &fp64, sizeof fp64)) &&
                  fp64.DoublePrecisionFloatShaderOps;
    HRESULT hr = D3DCompile(xf_source, sizeof xf_source - 1, "gx_xf", doubles ? wide : NULL, NULL, "main", "vs_5_0",
                            D3DCOMPILE_WARNINGS_ARE_ERRORS | D3DCOMPILE_IEEE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (err) {
        port_log("gx XF: %s\n", (const char *)ID3D10Blob_GetBufferPointer(err));
        ID3D10Blob_Release(err);
    }
    if (FAILED(hr)) return 0;
    const void *data = ID3D10Blob_GetBufferPointer(code);
    SIZE_T size = ID3D10Blob_GetBufferSize(code);
    int ok = SUCCEEDED(ID3D11Device_CreateVertexShader(g_gfx.dev, data, size, NULL, &s_shader)) &&
             SUCCEEDED(ID3D11Device_CreateInputLayout(g_gfx.dev, elements, _countof(elements), data, size, &s_layout)) && buffers();
    ID3D10Blob_Release(code);
    return ok;
}

int gx_xf_supported(void)
{
    /* Emboss and NBT need the two tangent vectors absent from the input layout. */
    for (u32 i = 0; i < 8 && i < (g_gx.xf[0x103f] & 15u); i++) {
        u32 info = g_gx.xf[0x1040 + i], src = info >> 7 & 31u;
        u32 type = info >> 4 & 7u;
        if (type == 1 || ((src == 3 || src == 4) && type != 2 && type != 3)) return 0;
    }
    return 1;
}

void gx_xf_reserve(u32 count, u32 n)
{
    if (!s_data || (s_vertex + s_vertices + count <= VERTICES && s_index + s_indices + n <= INDICES && gx_xf_table_room())) return;
    gx_submit_sync(); /* the display pass reads what is about to be discarded */
    rewind_buffer();
}

static int map(void)
{
    D3D11_MAPPED_SUBRESOURCE m;
    if ((!s_shader && !init()) ||
        FAILED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)s_data, 0,
                                       s_fresh ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m))) {
        port_log("gx XF: GPU initialization or upload failed, using CPU\n");
        gx_xf_drop();
        gx_xf_gpu = 0;
        return 0;
    }
    s_mapped = (u8 *)m.pData;
    s_fresh = 0;
    return 1;
}

int gx_xf_upload(const GxIn *in, u32 count, const u32 *indices, u32 n, const D3D11_VIEWPORT *vp, int fx, int fy)
{
    if (!s_mapped && !map()) return 0;
    XfVertex *v = (XfVertex *)s_mapped + s_vertex + s_vertices;
    u32 *dst = (u32 *)(s_mapped + INDEX_BYTES) + s_index + s_indices;
    u32 draw = gx_xf_record((u32 (*)[4])(s_mapped + TABLE_BYTES), in, count, vp, fx, fy);
    for (u32 i = 0; i < count; ++i) {
        memcpy(&v[i], &in[i], offsetof(XfVertex, rest));
        memcpy(v[i].rest, in[i].col, sizeof v[i].rest);
        v[i].draw = draw;
    }
    if (indices) {
        for (u32 i = 0; i < n; ++i) dst[i] = s_vertices + indices[i];
    } else {
        for (u32 i = 0; i < n; ++i) dst[i] = s_vertices + i;
    }
    s_vertices += count;
    s_indices += n;
    s_view = *vp;
    return 1;
}

void gx_xf_commit(const D3D11_RECT *sc)
{
    s_box = *sc;
    gx_xf_pending = 1;
    if (!gx_submit_batch_enabled) gx_submit_sync();
}

void gx_xf_input(int display)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    UINT stride = sizeof(XfVertex), offset = 0;
    ID3D11DeviceContext_IASetInputLayout(c, s_layout);
    ID3D11DeviceContext_IASetVertexBuffers(c, 0, 1, &s_data, &stride, &offset);
    ID3D11DeviceContext_IASetIndexBuffer(c, s_data, DXGI_FORMAT_R32_UINT, INDEX_BYTES);
    ID3D11DeviceContext_VSSetShader(c, s_shader, NULL, 0);
    ID3D11DeviceContext_VSSetShaderResources(c, 0, 1, &s_table);
    ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 1, &s_switch[display]);
}

void gx_xf_flush(void)
{
    unmap();
    gx_xf_pending = 0;
    gx_submit_xf(s_index, s_indices, s_vertex, &s_view, &s_box);
    s_vertex += s_vertices, s_index += s_indices;
    s_vertices = s_indices = 0;
}
#endif
