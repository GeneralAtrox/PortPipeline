/* The host holds gamma EDRAM in linear floats so blending and gamma
 * fetches from resolves operate in linear space. When the next draw uses
 * the same surface as plain 8_8_8_8, expose its stored RGB bits first.
 * Renegade Ops does this between its colour grade and its overlay. */
static void colour_view_transition(void)
{
    static XbHostTex *last, copy;
    static int prev = -1;
    static unsigned frame;
    static ID3D11PixelShader *ps;
    XbHostTex *t = s_target[0];
    int convert = t && t == last && frame == s_frames && prev == 1 && s_target_fmt[0] == 0;
    D3D11_VIEWPORT vp = {0};
    const float k[8] = {0};
    HRESULT hr;

    last = t;
    prev = s_target_fmt[0];
    frame = s_frames;
    if (!convert || !t->rtv || !t->tex) return;
    if (!ps) {
        /* Inverse of shader_convert.py's xb_pwl. Alpha is always linear. */
        const char *src =
            "Texture2D t : register(t0);"
            "float4 main(float4 p : SV_Position) : SV_Target {"
            " float4 c = t.Load(int3(p.xy, 0));"
            " float3 v = saturate(c.rgb) * 1024.0;"
            " float3 g = min(min(v, v * 0.5 + 32), min(v * 0.25 + 64, v * 0.125 + 128));"
            " return float4(min(round(g), 255.0) / 255.0, c.a); }";
        ID3DBlob *code = compile(src, "ps_5_0", "EDRAM gamma view");
        hr = ID3D11Device_CreatePixelShader(s_dev, ID3D10Blob_GetBufferPointer(code),
                                            ID3D10Blob_GetBufferSize(code), 0, &ps);
        ID3D10Blob_Release(code);
        if (FAILED(hr)) gpu_fail("EDRAM gamma shader", hr);
        port_log("d3d EDRAM gamma view: %ux%u, before %08x\n", t->w, t->h, s_ps_addr);
    }
    if (!copy.tex || copy.w != t->w || copy.h != t->h || copy.format != t->format) {
        D3D11_TEXTURE2D_DESC desc;
        if (copy.srv) ID3D11ShaderResourceView_Release(copy.srv);
        if (copy.tex) ID3D11Texture2D_Release(copy.tex);
        ID3D11Texture2D_GetDesc(t->tex, &desc);
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        hr = ID3D11Device_CreateTexture2D(s_dev, &desc, 0, &copy.tex);
        if (FAILED(hr)) gpu_fail("EDRAM gamma copy", hr);
        hr = ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)copy.tex, 0, &copy.srv);
        if (FAILED(hr)) gpu_fail("EDRAM gamma view", hr);
        copy.w = t->w;
        copy.h = t->h;
        copy.format = t->format;
    }
    ID3D11DeviceContext_CopyResource(s_ctx, (ID3D11Resource *)copy.tex, (ID3D11Resource *)t->tex);
    vp.Width = (FLOAT)t->w;
    vp.Height = (FLOAT)t->h;
    vp.MaxDepth = 1;
    resolve_blit(&copy, t, &vp, k, ps);
}
