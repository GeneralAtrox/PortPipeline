/* Shared setup and submission state for the PowerVR D3D11 scene. */
#ifndef PVR_PIPELINE_H
#define PVR_PIPELINE_H

#include "pvr_int.h"

extern ID3D11Buffer *g_pvr_frame_cb;
extern ID3D11DepthStencilView *g_pvr_dsv;
extern ID3D11ShaderResourceView **g_pvr_batch_srvs;

/* pvr_uv_clamp.c: the scene's triangles as runs with the same texture coordinate limits (lowest u, v, highest u, v), in
 * the scene's order; one run per batch unless a batch's pictures differ. srv: each batch's texture. */
typedef struct PvrUvRun {
    u32 batch, first, count; /* vertices */
    f32 lim[4];
} PvrUvRun;
const PvrUvRun *pvr_uv_runs(const PvrScene *s, ID3D11ShaderResourceView *const *srv, u32 *count);

int pvr_upload_scene(PvrScene *s, f32 *scale);
void pvr_bind_pipeline(void);

/* pvr_scrub.c: the Scrubber's draw-id recording (scrub_pick.h) */
void pvr_scrub_begin(void), pvr_scrub_end(void);
int rewind_preview_skip_draw(void); /* base/rewind_preview.h: this replayed render is before the wanted frame */
void pvr_scrub_draw(const PvrBatch *b, u32 list, int autosort);

#endif
