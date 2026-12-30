/* The CPU vertex path's buffers, included by xbp_d3d_gpu.c: the draw's host vertices into the vertex ring (made by the
 * batch job, or copied), widened for Hor+, texture coordinates scaled to texels; then its indices. */
static int hv_buffers(const XbpHv *v, u32 nv, const XbpIndices *ix, u32 ni, const XbpTexInfo *ti, u32 slots, int keep_uv,
                      int pre, int wide, int *scene, u32 *ibase, const XbpVshBatch *job)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    u8 *pv, *pi;
    u32 vbase;
    if ((pv = (u8 *)map(s_vb, &s_vpos, nv, RING_V)) == NULL) return 0;
    vbase = s_vpos;
    if (job) xbp_vsh_fill(job, (XbpHv *)pv + vbase, nv);
    else memcpy(pv + (size_t)vbase * sizeof(XbpHv), v, (size_t)nv * sizeof(XbpHv));
    *scene = wide && perspective(v, nv, pre);
    if (*scene) widen_projection((XbpHv *)pv + vbase, v, nv, pre);
    if (*scene && !pre && g_wide_check) xbp_wide_check((XbpHv *)pv + vbase, nv, 1.0f / view_ratio());
    for (u32 i = 0; i < slots; i++) {
        if (keep_uv || !ti[i].w) continue;
        XbpHv *o = (XbpHv *)pv + vbase;
        for (u32 k = 0; k < nv; k++) {
            f32x *uv = i ? o[k].uv_extra[i - 1u] : o[k].uv;
            uv[0] /= (f32x)ti[i].w;
            uv[1] /= (f32x)ti[i].h;
        }
    }
    for (u32 k = 0; s_rects && k < nv; k++) memcpy(((XbpHv *)pv + vbase + k)->tex_z, s_rect_lim[k], sizeof s_rect_lim[k]);
    ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)s_vb, 0);
    if ((pi = (u8 *)map(s_ib, &s_ipos, ni, RING_I)) == NULL) return 0;
    *ibase = s_ipos;
    index_emit((u32 *)pi + *ibase, ix, vbase);
    ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)s_ib, 0);
    s_vpos += nv, s_ipos += ni;
    return 1;
}
