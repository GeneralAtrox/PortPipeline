/* What gc_gx_d3d.c (draws) and gc_gx_efb.c (EFB copies, frames) share: the EFB as a Direct3D 11 render target and
 * depth buffer at the console's own size, and the device objects made once. */
#ifndef GC_GX_DEV_H
#define GC_GX_DEV_H

#include "gc_gx.h"
#include "present.h"

#define GX_EFB_W 640u
#define GX_EFB_H 528u

typedef struct GxDev {
    int ready, failed;
    ID3D11Texture2D *efb, *depth;
    ID3D11RenderTargetView *efb_rtv;
    ID3D11ShaderResourceView *efb_srv;
    ID3D11DepthStencilView *dsv;
    ID3D11VertexShader *blit_vs;
    ID3D11PixelShader *blit_ps;
    ID3D11SamplerState *blit_samp;
    ID3D11Buffer *blit_cb;
    ID3D11ShaderResourceView *white; /* 1x1 white */
} GxDev;

extern GxDev g_gxd;

extern ID3D11RenderTargetView *gx_logic_rtv;
extern ID3D11PixelShader *gx_logic_ps, *gx_logic_ps_early;
void gx_logic_init(void);
int gx_logic_on(u32 bm);
ID3D11BlendState *gx_blend_state(float factor[4]); /* gc_gx_logic.c: BP 0x41/0x42/0x43 as the output merger's state */
ID3D11DepthStencilState *gx_depth_state(void);    /* BP 0x40 */
ID3D11BlendState *gx_bitwise_blend(u32 op, UINT8 mask);
ID3D10Blob *gx_compile_tev(const char *entry, const char *profile);

int gx_outside(const GxVtx *vertices, u32 count, const D3D11_VIEWPORT *vp, const D3D11_RECT *sc);
int gx_dev_ready(void);  /* gc_gx_d3d.c: the device objects, made on first use; 0 if there is no device */
void gx_efb_clear(int all); /* gc_gx_efb.c: the EFB to BP's clear colour and depth (all: whatever the masks) */
void gx_efb_report(void);
u32 gx_frame_draws(int reset);

/* Submission, under the base's graphics lock. The blit/clear paths invalidate context state after flushing it. */
#define GX_RING_BYTES (16u << 20)
#define GX_BATCH_VERTICES 2048u
typedef struct GxPipeline {
    ID3D11RenderTargetView *rt;
    ID3D11BlendState *blend;
    ID3D11DepthStencilState *depth;
    ID3D11RasterizerState *raster;
    ID3D11PixelShader *ps;
    ID3D11ShaderResourceView *srv[8];
    ID3D11SamplerState *smp[8];
    float factor[4];
} GxPipeline;

extern int gx_submit_batch_enabled;
void gx_submit_init(ID3D11Buffer *vb, ID3D11Buffer *cb, ID3D11InputLayout *layout, ID3D11VertexShader *vs);
void gx_submit_bind(const GxPipeline *state, const u32 words[GX_TEV_CB_WORDS]);
void gx_submit_view(const D3D11_VIEWPORT *view, const D3D11_RECT *scissor);
GxVtx *gx_submit_map(u32 count);
void gx_submit_unmap(void);
void gx_submit_draw(u32 count);
GxVtx *gx_submit_batch(u32 count);
void gx_submit_flush(void);
void gx_submit_boundary(void); /* takes the lock if batching is enabled */
void gx_submit_invalidate(void);
void gx_submit_report(void);

#endif
