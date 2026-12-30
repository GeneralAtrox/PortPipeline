/* Texture limits for flat art cut from a larger texture (a font line, a HUD row) when the back buffer is drawn finer than
 * the title's size, included by xbp_d3d_gpu.c: base/uv_clamp.h finds each quad's picture, and the fixed-function pixel
 * shader keeps stage 0's coordinates inside it (misc.w bit 512, the limits in the vertex's tex_z, which only cube maps
 * read). Pretransformed draws and draws with W 1 all over; a perspective draw, a mip-mapped, cube, replaced or offscreen
 * texture, a coordinate outside 0..1 and quads that share vertices keep the plain filter, as does every draw at the
 * title's own size. Vertex programs on the GPU (--xbox-gpu-vertex) and pixel-shader programs are not covered: the
 * first keeps no host vertices, and what the second does with a coordinate is the title's. */
#include "uv_clamp.h"
#define RECT_QUADS 1024u
static f32x s_rect_lim[RECT_QUADS * 6u][4];
static int s_rects; /* this draw's vertices take s_rect_lim */

static int rect_texture(ID3D11ShaderResourceView *srv, const XbpTexInfo *t, u32 mip)
{
    D3D11_TEXTURE2D_DESC d;
    ID3D11Resource *r;
    if (!srv || !t->w || !t->h || t->cube) return 0;
    ID3D11ShaderResourceView_GetResource(srv, &r);
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)r, &d);
    ID3D11Resource_Release(r);
    return d.Width == t->w && d.Height == t->h && (!mip || d.MipLevels == 1u);
}

/* scaled: stage 0's coordinates are in texels, not 0..1 */
static int rect_limits(const XbpHv *v, u32 nv, const XbpIndices *ix, u32 ni, int pre, const XbpTexInfo *t, int scaled)
{
    static UvQuad quads[RECT_QUADS];
    static u32 idx[RECT_QUADS * 6u], first[RECT_QUADS];
    static u16 owner[RECT_QUADS * 6u];
    const f32x size[2] = {(f32x)t->w, (f32x)t->h};
    u32 count = 0;
    if (ni % 6u || ni > RECT_QUADS * 6u || nv > RECT_QUADS * 6u) return 0;
    for (u32 k = 0; !pre && k < nv; k++)
        if (v[k].p[3] != 1.0f) return 0;
    index_emit(idx, ix, 0);
    memset(owner, 0, nv * sizeof *owner);
    for (u32 i = 0; i < ni; i += 6u) {
        f32x corner[6][4];
        u32 k = 0, flat = 1;
        for (; k < 6u; k++) {
            u32 at = idx[i + k];
            if (at >= nv || (owner[at] && owner[at] != i / 6u + 1u)) return 0;
            owner[at] = (u16)(i / 6u + 1u);
            const XbpHv *p = v + at, *o = v + idx[i];
            flat &= p->p[3] > 0 && p->p[3] == o->p[3] && p->p[2] == o->p[2];
            corner[k][0] = p->p[0] / p->p[3], corner[k][1] = p->p[1] / p->p[3];
            corner[k][2] = scaled ? p->uv[0] / size[0] : p->uv[0], corner[k][3] = scaled ? p->uv[1] / size[1] : p->uv[1];
        }
        if (flat && uv_quad_read(corner, size, &quads[count])) first[count++] = i;
    }
    if (!count) return 0;
    for (u32 k = 0; k < nv; k++)
        s_rect_lim[k][0] = s_rect_lim[k][1] = -UV_OPEN, s_rect_lim[k][2] = s_rect_lim[k][3] = UV_OPEN;
    uv_quads_join(quads, count);
    for (u32 q = 0; q < count; q++) {
        f32x lim[4];
        uv_quad_limits(&quads[q], size, lim);
        for (u32 k = 0; k < 6u; k++) memcpy(s_rect_lim[idx[first[q] + k]], lim, sizeof lim);
    }
    return 1;
}
