/* In-between frames for any game, from what it drew. The display draws of the last two scenes are kept (GxScene); each
 * triangle of the newer one is paired with the same triangle a tick before (gc_gx_pair.c), and a picture alpha of the way
 * between them is drawn into a target of its own (gc_gx_blend.c): 0 is the older scene's place, 1 the newer scene exactly.
 * The guest, its native EFB, its copies and its frame count see none of it.
 * Nearest existing: gc_gx_between.h (an add-on moves the vertices itself, at one moment only); port/pvr/pvr_blend.c (the
 * same idea on the Dreamcast's screen-space polygons). */
#ifndef GC_GX_INTERP_H
#define GC_GX_INTERP_H
#include "gc_gx_pass.h"

#define GX_MOVE_MAX 80.0f /* pixels of the 640x480 screen a vertex may move in a tick and still be the same one */

#ifndef GC_GPU_REPLAY
typedef struct GxMove { /* back to the scene before: what to add to the newer scene's vertex, and its colours then */
    f32 pos[4], uv[2][3];
    u8 col[2][4];
} GxMove;

typedef struct GxPart { /* one GX draw */
    u32 first, count, sig;
    int world; /* perspective: orthographic draws are never moved */
} GxPart;

enum { GX_OP_DRAW, GX_OP_CLEAR, GX_OP_COPY };
typedef struct GxOp {
    u32 kind;
    GxPacket p;    /* a clear: its view, blend, factor and depth states; a copy: srv[0], what later draws sample */
    D3D11_BOX box; /* a copy's source */
} GxOp;

#define GX_SCENE_OPS 8192u
#define GX_SCENE_PARTS 16384u
#define GX_SCENE_SETS 4096u /* TEV constants, 512 bytes each */
#define GX_SCENE_HELD 4096u /* a power of two */
#define GX_SCENE_COPIES 64u
typedef struct GxHeld {
    ID3D11ShaderResourceView *srv;
    int copy; /* an EFB copy's */
} GxHeld;

typedef struct GxScene {
    GxVtx *vtx;
    GxMove *move;
    GxOp *op;
    GxPart *part;
    u32 (*set)[128];
    GxHeld *held;            /* a reference on every texture the draws sample, each once */
    u32 count, room, ops, parts, sets, serial, helds, copies;
    f32 proj[6];             /* the first perspective projection (XF 0x1020..) */
    int has_proj, clears;    /* clears: its first op clears colour and depth of cx, cy, cw, ch */
    u32 cx, cy, cw, ch, x, y, w, h; /* x, y, w, h: the EFB's part copied to the XFB */
    u32 rect[4];             /* where that goes in rt (gx_blend_aim) */
    ID3D11RenderTargetView *rt;
    int ok;                  /* whole: it can be drawn again, and compared with */
    const char *why;         /* or why not */
} GxScene;

/* gc_gx_interp.c */
int gx_interp_option(const char *arg, const char *value); /* --present, --fps, --present-thread */
void gx_interp_allow(int live); /* a live play run: checks, replays and headless runs never blend */
void gx_interp_set(int on);
int gx_interp_mode(void);
void gx_interp_set_fps(u32 fps); /* the cap, 0 for none: 30 and below is the game's own frames only */
u32 gx_interp_fps(void);
int gx_interp_wanted(void);
f32 gx_interp_slack(void);     /* twice the pixels a draw may be outside the picture and still be kept (gx_outside) */
void gx_interp_tag(u32 tag);   /* an add-on may name the actor or part whose draws follow; 0: none. Equal tags pair */
void gx_interp_part(u32 n);    /* a GX draw joined the pending batch; done: the batch is drawn or dropped */
void gx_interp_parts_done(void);
void gx_interp_draw(const GxPacket *p, const u32 *words, u32 serial, const GxVtx *v);
void gx_interp_clear(const D3D11_VIEWPORT *view, ID3D11BlendState *blend, ID3D11DepthStencilState *depth, const float factor[4],
                     int both, const u32 area[4]);
void gx_interp_copy(ID3D11ShaderResourceView *view, const D3D11_BOX *box);
void gx_interp_break(const char *why); /* something drew that cannot be drawn again: this scene is shown as it is */
void gx_interp_drop(void);     /* the display targets changed: both scenes go */
int gx_interp_finish(u32 x, u32 y, u32 w, u32 h); /* at the XFB copy: 1 if the scene can be blended with the one before */
int gx_interp_refuse(const char *why); /* counts a tick shown as it was drawn; 0 */
int gx_interp_mid(void);       /* no thread: the picture half way, into the draw target; 1 if it is there */
void gx_interp_begin(void);    /* the next scene's draws follow */
GxScene *gx_interp_last(void); /* the scene before the one being drawn; NULL if it cannot be blended */
void gx_interp_report(void);

/* gc_gx_pair.c: fills s->move; NULL, or why the two are not blended */
const char *gx_pair(const GxScene *old, GxScene *s);

/* gc_gx_blend.c. ready, aim and drop: the game's thread; build: any one thread, no lock, no use of the device context;
 * draw: under gfx_lock, and the context's state is as it was after it */
int gx_blend_ready(void);
void gx_blend_aim(GxScene *s);
int gx_blend_build(const GxScene *s);
void gx_blend_draw(f32 alpha);
void gx_blend_drop(void);

/* gc_gx_present.c: the thread that draws and shows them. All of these: the game's thread */
int gx_present_option(const char *arg, const char *value);
void gx_present_allow(int live);
int gx_present_room(void);     /* the thread is up, and the rate has room for a moment between two ticks */
void gx_present_hold(void);    /* it lets go of the frame target and the scenes, until go */
int gx_present_hand(void);     /* the scene just finished is its to show: 1, and no frame of the game's own is shown */
int gx_present_handed(void);
void gx_present_go(void);      /* the tick's end is done with the frame target */
void gx_present_show(void);    /* the game's own frame, as present_show */
void gx_present_report(void);
#else
static inline int gx_interp_wanted(void) { return 0; }
static inline f32 gx_interp_slack(void) { return 4.0f; }
static inline void gx_interp_part(u32 n) { (void)n; }
static inline void gx_interp_parts_done(void) {}
static inline void gx_interp_draw(const GxPacket *p, const u32 *words, u32 serial, const GxVtx *v)
{
    (void)p, (void)words, (void)serial, (void)v;
}
static inline void gx_interp_clear(const D3D11_VIEWPORT *view, ID3D11BlendState *blend, ID3D11DepthStencilState *depth,
                                   const float factor[4], int both, const u32 area[4])
{
    (void)view, (void)blend, (void)depth, (void)factor, (void)both, (void)area;
}
static inline void gx_interp_copy(ID3D11ShaderResourceView *view, const D3D11_BOX *box) { (void)view, (void)box; }
static inline void gx_interp_break(const char *why) { (void)why; }
static inline void gx_interp_drop(void) {}
static inline void gx_interp_begin(void) {}
static inline void gx_interp_report(void) {}
static inline void gx_present_go(void) {}
static inline void gx_present_show(void) { present_show(); }
#endif
#endif
