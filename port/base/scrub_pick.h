/* The Scrubber's native-resolution pixel picking, shared by every Direct3D 11 console (scrub_pick.c, scrub_pick_out.c).
 * While the Scrubber is open (or armed for one frame), the console's draw hook records a companion pass before each real
 * draw: the console's own pixel shader, compiled with PICK_PASS (scrub_pick_prelude), writes a token per visible pixel
 *   bits 0..13 draw id (1 up), bit 15 post, bits 16..23 alpha, bits 24..31 depth
 * into UAV targets: u_opaque (the last opaque writer), u_count and u_stack (7 slices, the draws in front of it), with
 * each one's own 32-bit depth in u_depth and the opaque writer the last one replaced in u_opaque_prev.
 * Nothing exists while the Scrubber is closed: scrub_pick_close frees every GPU object and the draw table. */
#ifndef SCRUB_PICK_H
#define SCRUB_PICK_H
#include "present.h"

#ifdef __cplusplus
extern "C" {
#endif
struct Json;

typedef enum ScrubPassType { SCRUB_OPAQUE, SCRUB_ALPHA, SCRUB_HUD, SCRUB_SHADOW, SCRUB_POST } ScrubPassType;
enum { SCRUB_MAX_DRAWS = 16384, SCRUB_STACK = 7, SCRUB_LAYERS = 9, SCRUB_MAX_SELECT = 8 };

typedef struct ScrubTexInfo {
    u32 slot, guest_addr, w, h, fmt, hash, mips;
    u64 key64;         /* the content hash a texture pack or a texture hook matches; 0 if the console has none */
    char fmt_name[16]; /* "DXT1", "ARGB1555_VQ" */
    char uv_smp[28];   /* wrap and filter: "wrap/clamp lin" */
    char src_pack[40]; /* where the texels came from: "ram", "rtt", "pack:hit(wide)" */
} ScrubTexInfo;

/* What the console says about one draw (scrub_pick_add_draw); the base adds pixel_count and bbox after the frame. */
typedef struct ScrubDrawInfo {
    u32 draw_id;
    int pass_type;
    u32 prim, vtx_count, tri_count, shader_vs_hash, shader_ps_hash;
    u32 tex_count, tex_total;    /* tex_total: every texture bound, of which tex[] has the first tex_count; 0 if not told */
    ScrubTexInfo tex[4];
    char blend[40], depth[40], alpha_test[24], fog[24], cull[16];
    int scissor[4], viewport[4]; /* x, y, w, h; a scissor with w 0 is off */
    u32 guest_pc, caller_n, caller_stack[8];
    u32 pixel_count, bbox[4];    /* filled by the base: frame pixels x0, y0, x1, y1 (inclusive) */
    u32 alpha_cut;               /* 1: the draw blends by its own alpha, so pixels of alpha 0 are not part of it */
    char geo[24], vpath[32];     /* "triangles"; which vertex path drew it, and why not the faster one */
    char wide[32], rt_desc[32];  /* how a wide window treats it ("hor_plus_3d(1.200)"); the target it draws into */
    char vs_desc[32], ps_desc[32], stencil[48];
    int guest_vp[4];             /* x, y, w, h in the console's own pixels; w 0: not told */
} ScrubDrawInfo;

typedef struct ScrubHitLayer {
    u32 draw_id, depth, alpha;
    int pass_type;
    f32 z;     /* the depth as drawn, at 32 bits (depth is its top 8) */
    int under; /* 1: an opaque draw that a later opaque draw covered at this pixel */
} ScrubHitLayer;

typedef struct ScrubHitStack { /* the draws at one pixel, topmost (drawn last) first */
    u32 count;
    ScrubHitLayer layer[SCRUB_LAYERS];
    int have_rgba;
    u8 rgba[4]; /* the finished frame's pixel there */
} ScrubHitStack;

extern volatile int g_scrub_arm_next;     /* set to record the next frame; the console's scrub_pick_begin_frame consumes it */
extern int g_scrub_pick_active;  /* this frame's draws are being recorded */
extern int g_scrub_replaying;    /* a preview replay is running (never arms, never changes the live history) */
extern int g_scrub_near_high;    /* set by the console before scrub_pick_begin_frame: a larger depth is nearer (the PowerVR's 1/w) */

/* --- console side: one frame --- */
const char *scrub_pick_prelude(void);                    /* HLSL to put before the console's source, with PICK_PASS 1 */
void scrub_pick_begin_frame(u32 canvas_w, u32 canvas_h); /* 0,0 advertises support without consuming an arm */
void scrub_pick_set_view_rect(u32 x, u32 y, u32 w, u32 h); /* where the canvas lies in g_gfx.frame (default: all) */
u32 scrub_pick_add_draw(const ScrubDrawInfo *info);      /* the draw's id, 0 if it is not recorded */
/* Around the companion draw: the console has everything bound for its real draw, and calls its own Draw between these
 * (once, or once per scissor band). begin saves the output merger and pixel shader, binds ps_pick and the UAVs, and
 * returns 0 if it cannot (then there is no end). end restores them. */
int scrub_pick_begin_draw(u32 draw_id, ID3D11PixelShader *ps_pick);
void scrub_pick_end_draw(void);
void scrub_pick_end_frame(void);                         /* after gfx_resolve: the native snapshot and the per-draw stats */
void scrub_pick_close(void);                             /* frees everything */
/* This frame cannot be recorded: frees everything, and the Scrubber opens at once with its thumbnails instead of asking
 * for another frame. Closing the Scrubber, or a new request, allows one more try. */
void scrub_pick_fail(const char *why);
int scrub_pick_failed(void);

/* --- scrubber side --- */
int scrub_pick_has_frame(void);
void scrub_pick_frame_size(u32 *w, u32 *h);
ID3D11ShaderResourceView *scrub_pick_overlay(int mode);  /* mode 0: the frame with the selection, 1: the draw-id map */
int scrub_pick_probe(int fx, int fy, ScrubHitStack *out); /* a 1 x 1 read of the frame pixel's layers; 0 if none */
const ScrubDrawInfo *scrub_pick_draw_info(u32 id);
void scrub_pick_hover(u32 id);                           /* 0 clears */
int scrub_pick_select(int fx, int fy, int layer, int toggle); /* selects the layer's draw at the pixel; 1 if it did */
void scrub_pick_select_clear(void);
u32 scrub_pick_selected_count(void);
void scrub_pick_write_json(struct Json *j, int compact, int native); /* ",\n  \"capture_resolution\":..,\n  \"selected_draws\":[..]" */
int scrub_pick_write_bmp(const char *path, int mode);    /* mode -1: the native frame; 0, 1: the overlays; 0 on failure */
const char *scrub_pass_name(int pass_type);

/* --- options and headless driving --- */
int scrub_pick_option(const char *arg, const char *value); /* --scrub-pick-at X,Y[:LAYER|all]; notes --scrub-at V[:AGE] */
int scrub_pick_shot_age(void);                           /* -1: --scrub-at without an age (the old shot) */
int scrub_pick_headless_wanted(void);                    /* --scrub-pick-at was given */
void scrub_pick_poll(u32 vblank);                        /* each frame: arms the frame before --scrub-at's vertical blank */
int scrub_pick_hold(void);                               /* 1: the Scrubber waits one more frame for a segmented one */
void scrub_pick_headless_select(void);                   /* the --scrub-pick-at pixel, once the frame exists */
#ifdef __cplusplus
}
#endif
#endif
