/* The TEV shader's entry points, compiled once at start, and which one a draw takes. A draw whose alpha test passes
 * whatever the alpha is takes an entry without the discard: with one in the shader the GPU has to run it before it can
 * update depth, so everything hidden behind a wall is still shaded. Without one it tests depth first. The picture is the
 * same either way, for early and late Z. GC_GX_OPAQUE=0 keeps the tested entries for every draw, for comparing.
 *
 * Nearest existing: gc_gx_tev.c holds the source and its constants; gc_gx_logic.c the logic ops' output side. */
#define COBJMACROS
#include <windows.h>
struct ID3D10Effect;
#include <d3dcompiler.h>
#include <string.h>
#include "gc_gx_fcap.h"
#include "base.h"
#include "play_hitch.h"

static ID3D11PixelShader *s_ps, *s_ps_early, *s_opaque, *s_opaque_logic;
static u64 s_picked[2]; /* draws: tested, opaque */

#ifdef GC_GPU_REPLAY
#include "gx_tev_vs.h"
#include "gx_tev_ps.h"
#include "gx_tev_early.h"
#include "gx_tev_logic.h"
#include "gx_tev_logic_early.h"
#include "gx_tev_opaque.h"
#include "gx_tev_opaque_logic.h"
#endif

ID3D10Blob *gx_compile_tev(const char *entry, const char *profile)
{
#ifdef GC_GPU_REPLAY
    /* Each entry point by its exact name: an early-Z entry run as its late-Z twin would not write depth for a fragment
     * the alpha test discards (gc_replay_build.py compiles them all) */
    static const struct { const char *entry; const void *bytes; size_t size; } k_code[] = {
        {"vs_main", gx_tev_vs, sizeof gx_tev_vs}, {"ps_main", gx_tev_ps, sizeof gx_tev_ps},
        {"ps_early", gx_tev_early, sizeof gx_tev_early}, {"ps_logic", gx_tev_logic, sizeof gx_tev_logic},
        {"ps_logic_early", gx_tev_logic_early, sizeof gx_tev_logic_early},
        {"ps_tev_opaque", gx_tev_opaque, sizeof gx_tev_opaque},
        {"ps_tev_opaque_logic", gx_tev_opaque_logic, sizeof gx_tev_opaque_logic}};
    ID3D10Blob *code = NULL;
    u32 i = 0;
    (void)profile;
    while (i < _countof(k_code) && strcmp(entry, k_code[i].entry)) i++;
    if (i == _countof(k_code)) {
        port_log("gx: the replay has no compiled TEV entry point %s\n", entry);
        return NULL;
    }
#ifdef GC_REPLAY_TESTS
    if (gx_replay_plant == 5 && (i == 2u || i == 4u)) i--; /* plant: early-Z entries aliased to late-Z */
#endif
    if (SUCCEEDED(D3DCreateBlob(k_code[i].size, &code))) memcpy(ID3D10Blob_GetBufferPointer(code), k_code[i].bytes, k_code[i].size);
    return code;
#else
    static const D3D_SHADER_MACRO opaque[] = {{"TEV_OPAQUE", "1"}, {NULL, NULL}}, lerp[] = {{"TEV_LERP", "1"}, {NULL, NULL}};
    const D3D_SHADER_MACRO *defines = !strncmp(entry, "ps_tev_opaque", 13) ? opaque : !strcmp(entry, "vs_lerp") ? lerp : NULL;
    ID3D10Blob *code = NULL, *err = NULL;
    HRESULT hr = D3DCompile(gx_tev_hlsl, strlen(gx_tev_hlsl), "gx_tev", defines, NULL, entry, profile,
                            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (FAILED(hr)) port_log("gx: the TEV shader's %s does not compile: %s\n", entry, err ? (const char *)ID3D10Blob_GetBufferPointer(err) : "?");
    if (err) ID3D10Blob_Release(err);
    return SUCCEEDED(hr) ? code : NULL;
#endif
}

ID3D11PixelShader *gx_pixel_shader(const char *entry)
{
    ID3D11PixelShader *ps = NULL;
    u64 hitch = hitch_begin();
    ID3D10Blob *code = gx_compile_tev(entry, "ps_5_0");
    if (code && FAILED(ID3D11Device_CreatePixelShader(g_gfx.dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), NULL, &ps))) ps = NULL;
    if (code) ID3D10Blob_Release(code);
    hitch_end(HT_SHADER, hitch);
    return ps;
}

const D3D11_INPUT_ELEMENT_DESC gx_vertex_elements[GX_VERTEX_ELEMENTS] = {
    {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"COLOR", 1, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32_FLOAT, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 3, DXGI_FORMAT_R32G32B32_FLOAT, 0, 60, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 4, DXGI_FORMAT_R32G32B32_FLOAT, 0, 72, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 5, DXGI_FORMAT_R32G32B32_FLOAT, 0, 84, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 6, DXGI_FORMAT_R32G32B32_FLOAT, 0, 96, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 7, DXGI_FORMAT_R32G32B32_FLOAT, 0, 108, D3D11_INPUT_PER_VERTEX_DATA, 0}};

int gx_shader_init(ID3D11VertexShader **vs, ID3D11InputLayout **layout)
{
    char opt[2];
    ID3D10Blob *code = gx_compile_tev("vs_main", "vs_5_0");
    if (!code) return 0;
    int ok = SUCCEEDED(ID3D11Device_CreateVertexShader(g_gfx.dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), NULL, vs)) &&
             SUCCEEDED(ID3D11Device_CreateInputLayout(g_gfx.dev, gx_vertex_elements, GX_VERTEX_ELEMENTS, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), layout));
    ID3D10Blob_Release(code);
    if (!ok || (s_ps = gx_pixel_shader("ps_main")) == NULL || (s_ps_early = gx_pixel_shader("ps_early")) == NULL) return 0;
    gx_logic_init();
    if (GetEnvironmentVariableA("GC_GX_OPAQUE", opt, sizeof opt) == 1 && opt[0] == '0') return 1;
    s_opaque = gx_pixel_shader("ps_tev_opaque"); /* without them every draw takes the tested entries */
    if (gx_logic_ps) s_opaque_logic = gx_pixel_shader("ps_tev_opaque_logic");
    return 1;
}

/* BP 0xf3: two comparisons (bits 16..18 and 19..21: 0 never, 7 always) joined by bits 22..23 (and, or, xor, xnor) */
static int always_passes(u32 ac)
{
    u32 a = ac >> 16 & 7u, b = ac >> 19 & 7u;
    int fixed = (a == 0u || a == 7u) && (b == 0u || b == 7u);
    switch (ac >> 22 & 3u) {
    case 0: return a == 7u && b == 7u;
    case 1: return a == 7u || b == 7u;
    case 2: return fixed && a != b;
    default: return fixed && a == b;
    }
}

ID3D11PixelShader *gx_shader_pick(int logic)
{
    int early = g_gx.bp[0x43] >> 6 & 1u;
    ID3D11PixelShader *opaque = logic ? s_opaque_logic : s_opaque;
    if (opaque && always_passes(g_gx.bp[0xF3])) return s_picked[1]++, opaque;
    s_picked[0]++;
    if (logic) return early && gx_logic_ps_early ? gx_logic_ps_early : gx_logic_ps;
    return early ? s_ps_early : s_ps;
}

void gx_shader_report(void)
{
    port_log("gx shaders: %llu GX draws with an alpha test, %llu without\n", (unsigned long long)s_picked[0], (unsigned long long)s_picked[1]);
}
