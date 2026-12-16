/* D3D11 rasterizes points and lines at one physical pixel. Compile each
 * geometry stage only for titles that actually draw wider primitives.
 * gfx_shaders builds only a vertex/pixel pair. Use its compiler here. */
#include <d3dcompiler.h>
#include <math.h>

static ID3D11GeometryShader *expand_shader(int topo)
{
    static ID3D11GeometryShader *shaders[2];
    static int tried[2];
    const char *entry = topo == XG_LINES ? "gs_lines" : "gs_points";
    if (tried[topo]) return shaders[topo];
    tried[topo] = 1;
    HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
    pD3DCompile fn = dll ? (pD3DCompile)(void *)GetProcAddress(dll, "D3DCompile") : NULL;
    ID3DBlob *code = NULL, *err = NULL;
    HRESULT hr = fn ? fn(k_main, strlen(k_main), "xbp_expand", NULL, NULL, entry, "gs_5_0", 0, 0, &code, &err) : E_FAIL;
    if (SUCCEEDED(hr))
        hr = ID3D11Device_CreateGeometryShader(g_gfx.dev, ID3D10Blob_GetBufferPointer(code),
                                              ID3D10Blob_GetBufferSize(code), NULL, &shaders[topo]);
    if (FAILED(hr)) port_log("d3d: %s failed (%08lx): %s\n", entry, (unsigned long)hr,
                             err ? (const char *)ID3D10Blob_GetBufferPointer(err) : "");
    if (err) ID3D10Blob_Release(err);
    if (code) ID3D10Blob_Release(code);
    if (dll) FreeLibrary(dll);
    return shaders[topo];
}
