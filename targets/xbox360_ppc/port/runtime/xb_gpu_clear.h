/* XB_DEPTH=1: a clear of part of the depth/stencil surface, which a view clear cannot do: a quad at depth z over each rectangle (a scissor), depth
 * compared always and written, stencil replaced with the clear's value, no colour target bound. The game's state comes back with bind_targets
 * and the next draw, which binds everything it uses again */
static void depth_rects(u32 flags, float z, u32 stencil, const D3D11_RECT *hr, unsigned n)
{
    XbHostTex *d = depth_tex();
    D3D11_VIEWPORT vp;
    D3D11_MAPPED_SUBRESOURCE m;
    unsigned k, which = (flags >> 8) & 3;
    xb_gpu_filter_reset();   /* XB_SET_FILTER: the rectangles bind states of their own */
    if (!d || !s_zq_vs || !which) return;
    if (zlog_frame()) port_log("zrects %u: flags %x z %g, %u rectangles, the first %ld,%ld..%ld,%ld\n", xb_frame_number(), flags, (double)z, n, hr[0].left, hr[0].top, hr[0].right, hr[0].bottom);
    if (!s_zclear[which]) {
        D3D11_DEPTH_STENCIL_DESC ds;
        memset(&ds, 0, sizeof ds);
        ds.DepthEnable = (flags & 0x100) != 0;
        ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc = D3D11_COMPARISON_ALWAYS;
        ds.StencilEnable = (flags & 0x200) != 0;
        ds.StencilReadMask = ds.StencilWriteMask = 0xff;
        ds.FrontFace.StencilFailOp = ds.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
        ds.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
        ds.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
        ds.BackFace = ds.FrontFace;
        ID3D11Device_CreateDepthStencilState(s_dev, &ds, &s_zclear[which]);
    }
    if (SUCCEEDED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)s_scale_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        float k4[4] = {z, 0, 0, 0};
        memcpy(m.pData, k4, sizeof k4);
        ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)s_scale_cb, 0);
    }
    ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 0, 0, d->dsv);
    vp.TopLeftX = vp.TopLeftY = 0;
    vp.Width = (float)d->w;
    vp.Height = (float)d->h;
    vp.MinDepth = 0;
    vp.MaxDepth = 1;
    ID3D11DeviceContext_RSSetViewports(s_ctx, 1, &vp);
    ID3D11DeviceContext_RSSetState(s_ctx, s_raster_scissor);
    ID3D11DeviceContext_OMSetDepthStencilState(s_ctx, s_zclear[which], stencil & 255u);
    ID3D11DeviceContext_IASetInputLayout(s_ctx, 0);
    ID3D11DeviceContext_IASetPrimitiveTopology(s_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(s_ctx, s_zq_vs, 0, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(s_ctx, 3, 1, &s_scale_cb);
    ID3D11DeviceContext_GSSetShader(s_ctx, 0, 0, 0);
    ID3D11DeviceContext_PSSetShader(s_ctx, 0, 0, 0);
    for (k = 0; k < n; k++) {
        ID3D11DeviceContext_RSSetScissorRects(s_ctx, 1, &hr[k]);
        ID3D11DeviceContext_Draw(s_ctx, 3, 0);
    }
    ID3D11DeviceContext_RSSetState(s_ctx, s_raster);
    ID3D11DeviceContext_OMSetDepthStencilState(s_ctx, s_depth_off, 0);
    bind_targets();
}
