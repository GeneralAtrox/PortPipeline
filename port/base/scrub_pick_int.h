/* scrub_pick.c, scrub_pick_out.c and scrub_pick_dump.c's shared state: one set of GPU objects, alive only while the Scrubber is. */
#ifndef SCRUB_PICK_INT_H
#define SCRUB_PICK_INT_H
#include "scrub_pick.h"

/* The pick targets, bound at u2 up in this order. The depth's slices: the opaque writer's, the stack's 7, then the
 * covered opaque writer's. */
enum { SP_OPAQUE, SP_COUNT, SP_STACK, SP_DEPTH, SP_PREV, SP_TARGETS, SP_DEPTHS = SCRUB_STACK + 2, SP_UAVS = SP_TARGETS + 2 };

typedef struct ScrubSel {
    u32 id;
    int x, y, layer;
    ScrubHitStack stack;
} ScrubSel;

typedef struct ScrubPick {
    int ever, armed, have, hold, failed, probe_ok, near_high;
    u32 cw, ch, vx, vy, vw, vh, ndraw, hover, nsel;
    ID3D11Texture2D *tex[SP_TARGETS];
    ID3D11UnorderedAccessView *uav[SP_TARGETS];
    ID3D11ShaderResourceView *srv[SP_TARGETS];
    ID3D11Buffer *cb_pick, *stats, *stats_stage, *stats_init, *cs_cb, *ov_cb;
    ID3D11UnorderedAccessView *stats_uav;
    ID3D11ComputeShader *cs;
    ID3D11VertexShader *ov_vs;
    ID3D11PixelShader *ov_ps;
    GfxTex snap;                        /* g_gfx.frame, copied at native size */
    ID3D11Texture2D *ov_tex, *probe_stage, *rgba_stage;
    ID3D11RenderTargetView *ov_rtv;
    ID3D11ShaderResourceView *ov_srv;
    u32 ov_w, ov_h;
    ScrubDrawInfo *info;
    ScrubSel sel[SCRUB_MAX_SELECT];
} ScrubPick;
extern ScrubPick g_sp;

void scrub_pick_release_view(void); /* scrub_pick_out.c: the overlay's and the probe's objects */
int scrub_pick_stats(void);         /* scrub_pick_out.c: pixel counts and boxes into the draw table */
#endif
