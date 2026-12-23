/* wide_check.c, wide_check_image.c, wide_check_cull.c: the widescreen artifact check. When a 4:3 game is widened, some
 * of its picture can stay 4:3: a full-screen tint drawn at the old screen's size, a scissor left at 4:3 while the 3D
 * is drawn wide, a copy of the frame made at the original width. This check finds those in a headless replay, by
 * three detectors, plus a fourth that only reports:
 *
 *   draw      (cause)   the renderer hands over each draw's screen rectangle (wide_check_draw); a flat screen-space
 *                       draw that spans the picture's height with both side edges on the old 4:3 edges, a 4:3 scissor
 *                       around wide geometry, or a copy only the original width, is a finding.
 *   seam      (symptom) the finished frame: at each old 4:3 edge, the columns just inside against just outside. An
 *                       overlay left at 4:3 makes a step of one sign down most rows, the same at both edges.
 *   unfilled  (symptom) --wide-check-unfilled: the renderer clears to a sentinel colour (wide_check_clear_rgba) and
 *                       sentinel pixels left in the side strips at present time are counted. This changes the picture,
 *                       so it is a test mode of its own, never on in a proof that compares frames.
 *   cull      (report)  every perspective object's identity, box, depth and vertex count, frame by frame, to
 *                       objects.bin (wide_check_object); port/tools/wide_cull_check.py follows objects across frames
 *                       and reports kind=cull-4:3 when moving objects appear and vanish inside the side strips.
 *   --wide-check-cull-off  keeps a game's 4:3 cull (game.json wide_cull) for the oracle's second run.
 *
 * Options (wide_check_option, through gfx_option):
 *   --wide-check            all detectors on; off by default, and then nothing here runs: one test a frame
 *   --wide-check-unfilled   also the sentinel clear (implies --wide-check)
 *   --wide-check-dir DIR    where wide_check.txt, the crops and cull.csv go (default: wide_check)
 *   --wide-check-crops N    crops written for the first N findings (default 8)
 *   --wide-check-calibrate  also seam_calib.csv: each frame's seam measures at the 4:3 edges and at decoy columns
 *   --wide-check-shots F,.. the whole frame as DIR/shot_F.png at those frames (objects.bin's numbering)
 *   --wide-cull-only A,..   with game.json wide_cull "search": widen only these functions (wide_cull_search.py)
 * One line per finding goes to the game log and wide_check.txt as a run of frames ends (and at exit), coalesced by
 * (detector, identity). port/tools/wide_check.py applies the game's allow-list (game.json "wide_check_allow") and
 * gives the gate result. Nearest existing: present_edges.c gfx_bars_lit (counts lit bar pixels in a read-back frame,
 * for one proof; no per-draw view, no seam, no findings). */
#ifndef WIDE_CHECK_H
#define WIDE_CHECK_H

#include "base.h"

#ifdef __cplusplus
extern "C" {
#endif

extern int g_wide_check;  /* --wide-check: the only test a renderer makes when the check is off */
extern int g_wide_unfill; /* --wide-check-unfilled: clear to the sentinel */

/* A renderer's draw, in the frame's normalised coordinates: -1..1 is the whole frame (x right, y either way), so the
 * old 4:3 screen is -1/wide_k..1/wide_k across. The scissor in the same space (-1,-1,1,1 for none). */
typedef struct WideDraw {
    u32 index;          /* the draw's number in its frame: the one the frame capture (F9) and scrubber use */
    u64 id;             /* a stable identity across frames, for coalescing (the console's hash of what it is) */
    f32 x0, y0, x1, y1; /* the draw's bounding box, before the scissor */
    f32 sx0, sy0, sx1, sy1;
    int flat;           /* screen-space 2D (orthographic, no depth); 0: perspective geometry */
    int blend;          /* blending on */
    u32 colour;         /* its constant colour (RGBA, 0xRRGGBBAA), or 0 */
    u32 tex_w, tex_h;   /* its texture's size, 0 if none */
    const char *what;   /* the console's word for it ("texrect", "tri", "fill", ...) */
    const char *detail; /* more of the console's words (combiner, guest address), or NULL */
} WideDraw;

int wide_check_option(const char *arg, const char *value); /* 0 if not ours */
void wide_check_draw(const WideDraw *d);
/* A copy of the frame, or a render target an effect reads, that is only src_w of the frame's full_w wide. */
void wide_check_copy(u32 index, u64 id, u32 src_w, u32 full_w, const char *what);
/* An object drawn this frame (Part B, report-only): its identity and its box (same space as WideDraw). */
void wide_check_object(u64 id, f32 x0, f32 y0, f32 x1, f32 y1, f32 z0, f32 z1, u32 verts); /* z: depth range, verts */
void wide_check_set_edge(f32 edge); /* the 4:3 edge in frame half-widths, when it is not 1/wide_k */
/* The colour a renderer clears its frame to: black, or the sentinel with --wide-check-unfilled. */
const f32 *wide_check_clear_rgba(void);
void wide_check_present(void); /* present_show: the finished frame */
/* The scissor the device context has now (rasterizer scissor on), in WideDraw's space; -1,-1,1,1 if none. */
void wide_check_d3d_scissor(f32 s[4]);

/* wide_check.c, for the detectors */
typedef struct WideFinding {
    const char *detector;
    u64 id;
    char text[240];      /* the numbers */
    f32 crop[4];         /* the region to crop, in frame normalised coordinates (x0, y0, x1, y1), y down */
} WideFinding;
void wide_check_report(const WideFinding *f);
const char *wide_check_dir(void);
int wide_check_calibrating(void);
void wide_check_cull_frame(u32 frame); /* wide_check_cull.c: the frame's objects are all in */
void wide_check_cull_close(void);
u32 wide_check_frame(void); /* the frame objects.bin is recording (1 the first presented) */
u64 wide_check_hash(const void *p, size_t n, u64 h);

/* wide_check_image.c: the read-back frame's detectors; rgba rows of stride bytes, the 4:3 screen at scr (x, y, w, h) */
void wide_check_image(const u8 *rgba, u32 stride, u32 w, u32 h, const u32 scr[4], u32 frame);

#ifdef __cplusplus
}
#endif

#endif
