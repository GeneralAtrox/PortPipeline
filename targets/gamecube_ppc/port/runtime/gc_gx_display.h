#ifndef GC_GX_DISPLAY_H
#define GC_GX_DISPLAY_H
#include "gc_gx_dev.h"

/* The original EFB always receives the retail geometry. These are display-only. */
typedef void (*GxProjectionFn)(const f32 in[6], u32 ortho, f32 out[6]);
typedef int (*GxSpanFn)(const GxVtx *v, u32 n);
/* The first enabled texture's image + palette key (0 for an EFB copy or no texture).
 * Returning true omits only the display pass. The native EFB always gets the draw. */
typedef int (*GxDrawSkipFn)(u64 key, const GxVtx *v, u32 n, void *ctx);
typedef void (*GxOverlayFn)(ID3D11Device *, ID3D11DeviceContext *, ID3D11RenderTargetView *, const u32 rect[4]);
typedef void (*GxOverlayDrawFn)(ID3D11Device *, ID3D11DeviceContext *, ID3D11RenderTargetView *, const u32 rect[4], void *ctx);
/* Scene add-ons select work per original primitive, before batching. Insertion
 * runs with the display colour + depth available, immediately before that draw.
 * edit receives only the expanded presentation vertices, before Hor+. */
typedef void (*GxInsertFn)(void);
typedef void (*GxEditFn)(GxVtx *v, u32 n);
typedef struct GxScenePass { GxInsertFn insert; GxEditFn edit; int skip; } GxScenePass;
typedef GxScenePass (*GxSceneFn)(u64 key, const GxVtx *v, u32 n);
/* First nonempty pass in registration order wins. skip affects only the
 * display copy, even when the same pass inserts a replacement. */
int gx_scene_add(u32 owner, GxSceneFn select);
extern GxSceneFn gx_scene_hook;
extern GxEditFn gx_scene_edit;
extern GxProjectionFn gx_proj_hook;
extern GxOverlayFn gx_overlay_hook;
extern GxDrawSkipFn gx_draw_skip_hook;
extern unsigned gx_overlay_count;
int gc_display_available(void);
int gx_projection_add(u32 owner, GxProjectionFn fn, GxSpanFn span);
int gx_span_add(u32 owner, GxSpanFn span);
void gx_hor_plus(const f32 in[6], u32 ortho, f32 out[6]);
void gx_display_prepare(const GxVtx *v, u32 count, u64 key);
extern int gx_display_span;
/* In registration order, after resolve and before captures. One owner may filter draws. */
int gx_overlay_add(u32 owner, GxOverlayFn fn);
int gx_overlay_register(u32 owner, GxOverlayDrawFn fn, GxDrawSkipFn skip, void *ctx);
int gx_overlay_draw(void); /* 1 if one drew or copied anything */
/* An optional intermediate view. The callback receives a copy of each
 * expanded display batch and returns true if any geometry moved. */
typedef int (*GxBetweenFn)(GxVtx *, u32);
int gx_between_add(u32 owner, GxBetweenFn fn);
void gx_between_request(u32 owner, int enabled);
int gx_between_active(void);
int gx_between_wanted(void); /* active, or asked for from the next draw on */
int gx_between_show(int on);
extern ID3D11RenderTargetView *gx_between_rt;
extern ID3D11DepthStencilView *gx_between_depth;
/* Another target like the display's, for a second picture of a scene (gc_gx_blend.c) */
typedef struct GxTwin {
    ID3D11Texture2D *color, *resolve; /* resolve: with MSAA */
    ID3D11RenderTargetView *rt, *logic;
    ID3D11ShaderResourceView *srv; /* resolve's, or color's */
    ID3D11DepthStencilView *depth;
} GxTwin;
int gx_display_twin(GxTwin *t); /* 0 and nothing kept if it cannot be made */
void gx_display_twin_drop(GxTwin *t);
void gx_display_remove(u32 owner);
void gx_display_configure(u32 scale, u32 samples);
/* Zero scale selects exact dimensions, or the window when both are zero. */
void gx_display_size(u32 scale, u32 width, u32 height, u32 samples);
int gx_display_pending(void);
void gx_display_begin(void);
void gx_display_copy(u32 slot, const D3D11_BOX *rect);
extern ID3D11ShaderResourceView *gx_display_maps[8];
ID3D11ShaderResourceView *gx_display_map(u32 slot);
void gx_display_bind(ID3D11ShaderResourceView *const primary[8]);
void gx_display_batch(u32 n);
extern ID3D11RenderTargetView *gx_display_rt;
extern ID3D11DepthStencilView *gx_display_depth;
void gx_display_rect(D3D11_VIEWPORT *view, D3D11_RECT *sc);
/* Queued in the display pass (gc_gx_pass.h) */
void gx_display_draw(const GxVtx *vertices, u32 n, const GxPipeline *state, const u32 *words, u32 serial,
                     const D3D11_VIEWPORT *view, const D3D11_RECT *sc);
ID3D11ShaderResourceView *gx_display_resolve(void);
void gx_xf_display(GxVtx *out, const GxVtx *in, u32 n);
extern int g_wide_check; /* base/wide_check.c: --wide-check */
void gc_wide_check(const GxVtx *v, u32 n, u32 vat); /* gc_wide_check.c: the cull data's boxes, while drawing wide */
#endif
