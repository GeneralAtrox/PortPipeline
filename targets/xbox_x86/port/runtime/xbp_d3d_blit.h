static const char k_blit[] =
    "Texture2D t0 : register(t0); SamplerState s0 : register(s0);\n"
    "struct P { float4 p : SV_Position; float2 uv : TEXCOORD0; };\n"
    "P vs_main(uint id : SV_VertexID) { P o; o.uv = float2((id << 1) & 2, id & 2); o.p = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1); return o; }\n"
    "float4 ps_main(P i) : SV_Target { return float4(t0.Sample(s0, i.uv).rgb, 1); }\n";

/* Shared fullscreen pass for the Xbox renderer and scanout compositor. */
static void blit_factor(ID3D11RenderTargetView *target, ID3D11ShaderResourceView *source, D3D11_VIEWPORT vp,
                      ID3D11VertexShader *vs, ID3D11PixelShader *ps, ID3D11BlendState *blend, const float factor[4])
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    ID3D11ShaderResourceView *none[8] = {NULL};
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 8, none);
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &target, NULL);
    ID3D11DeviceContext_OMSetBlendState(c, blend, factor, ~0u);
    ID3D11DeviceContext_OMSetDepthStencilState(c, NULL, 0);
    ID3D11DeviceContext_RSSetState(c, NULL);
    ID3D11DeviceContext_RSSetViewports(c, 1, &vp);
    ID3D11DeviceContext_IASetInputLayout(c, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(c, vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, ps, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &source);
    ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &s_samp[2][2][0]);
    ID3D11DeviceContext_Draw(c, 3, 0);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, none);
    ID3D11DeviceContext_OMSetRenderTargets(c, 0, NULL, NULL);
    xbp_d3d_dirty_reset();
}
