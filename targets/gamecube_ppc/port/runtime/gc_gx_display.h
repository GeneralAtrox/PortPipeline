#ifndef GC_GX_DISPLAY_H
#define GC_GX_DISPLAY_H
#include "gc_gx_dev.h"

/* The original EFB always receives the retail geometry. These are display-only. */
typedef void (*GxProjectionFn)(const f32 in[6], u32 ortho, f32 out[6]);
typedef int (*GxSpanFn)(const GxVtx *v, u32 n);
/* The first enabled texture's image + palette key (0 for an EFB copy or no texture).
 * Returning true omits only the display pass. The native EFB always gets the draw. */
typedef int (*GxDrawSkipFn)(u64 key, const GxVtx *v, u32 n, void *ctx);
/* Optional pure pre-XF predicate. prim/count are the original GX draw, key is
 * the same first enabled texture as above. Zero promises the callback has no
 * work or side effects. NULL or nonzero requires CPU XF. On any CPU fallback
 * all callbacks retain their normal order, even those whose filter returned zero. */
typedef int (*GxDrawNeedCpuFn)(u32 prim, u32 count, u64 key, void *ctx);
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
int gx_scene_add_ex(u32 owner, GxSceneFn select, GxDrawNeedCpuFn filter, void *ctx);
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
/* The filter shares the skip callback's context and requires a skip callback. */
int gx_overlay_register_ex(u32 owner, GxOverlayDrawFn fn, GxDrawSkipFn skip, void *ctx, GxDrawNeedCpuFn filter);
int gx_overlay_draw(void); /* 1 if one drew or copied anything */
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
int gx_display_finer(void); /* 1 while the display target has more pixels than the EFB on an axis */
/* Queued in the display pass (gc_gx_pass.h) */
void gx_display_draw(const GxVtx *vertices, u32 n, const GxPipeline *state, const u32 *words, u32 serial,
                     const D3D11_VIEWPORT *view, const D3D11_RECT *sc);
ID3D11ShaderResourceView *gx_display_resolve(void);
int gx_xf_projection(f32 *scale, f32 *shift);
int gx_xf_sprite_candidate(u32 n);
int gx_display_needs_vertices(u32 count, u32 n);
int gx_hooks_need_cpu(u32 prim, u32 count, u64 key);
void gx_xf_display(GxVtx *out, const GxVtx *in, u32 n);
extern int g_wide_check; /* base/wide_check.c: --wide-check */
void gc_wide_check(const GxVtx *v, u32 n, u32 vat); /* gc_wide_check.c: the cull data's boxes, while drawing wide */
#endif
