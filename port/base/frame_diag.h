#ifndef PORT_FRAME_DIAG_H
#define PORT_FRAME_DIAG_H
#include "console.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { THUMB_W = 320, THUMB_H = 180, THUMB_PIXELS = THUMB_W * THUMB_H };
typedef struct Timing { double p50, p99, worst; } Timing;
typedef struct PlaySnapshot {
    Timing make, tick, draw;
    double fps;
    u64 late60, late144, repeat, samples;
    u32 window_start_vblank;
    int measured, pass;
} PlaySnapshot;
typedef struct LockSnapshot {
    u64 takes, waits, us;
    double pct;
    u32 dropped;
} LockSnapshot;
typedef struct SoundSnapshot {
    u64 gaps, gap_us, clipped;
    double peak, queued_ms, trim_pct;
    int ppm;
} SoundSnapshot;
typedef struct FrameInfo {
    u32 frame, vb, w, h, sw, reads;
    int visual_only; /* online or from an earlier timeline, never a checkpoint */
    u64 log_offset, time_ms;
    PlaySnapshot play;
    LockSnapshot lock;
    SoundSnapshot sound;
    ConsoleTelemetry kit;
    char extra[1024];
} FrameInfo;
void play_stats_snapshot(PlaySnapshot *p);
void gfx_lock_snapshot(LockSnapshot *p);
void audio_out_snapshot(SoundSnapshot *p);
void frame_diag_cpu(const u32 *rgb, u32 w, u32 h, u32 sw);
void frame_diag_poll(u32 frame);
void frame_diag_flush(void); /* retire staged live frames before pausing or switching sources */
#ifndef __cplusplus
/* The live presenter orders game and display submissions under gfx_lock.
 * Standalone renderers and fixed-clock diagnostics have no live queue. */
/* Staging textures: those on the GPU, never more than the frames-ahead limit, and those mapped for the worker. The
 * ring's size does not set how far the game gets ahead of the GPU; frame_present.h's capture_ahead does. */
enum { FRAME_STAGES = 8, FRAME_AHEAD = 2, FRAME_AHEAD_MAX = 4 };
typedef struct FrameView { /* a mapped staging texture: readable on any thread until its slot is released */
    int slot;
    u32 pitch;
    const u8 *pixels;
} FrameView;
typedef struct FrameDisplay {
    void (*submit)(void *texture);
    /* Releases the oldest done views, submits the frame, then maps up to two finished ones, oldest first. It waits for
     * the GPU when more than the frames-ahead limit are pending or every slot is taken, or with submitted NULL, which
     * submits nothing. */
    unsigned (*poll)(int *submitted, FrameView view[2], unsigned done);
    unsigned (*room)(unsigned done); /* releases as many, then the free slots. poll needs one */
    int (*peek)(int slot, u32 *pixels);
    void (*reset)(void);
} FrameDisplay;
__declspec(selectany) const FrameDisplay *frame_display = NULL;
#endif
void frame_diag_reset(void);
int frame_diag_latest(const char *path, u32 *frame);
void frame_diag_shutdown(void);
void frame_diag_truncate(u32 vb);
void frame_diag_json(struct Json *j, int age, const char *bmp);
/* Metadata lives until eviction. The last 16 distinct pixel lookups stay
 * valid together (until eviction, truncate or reset). */
const FrameInfo *frame_history(int age, const u32 **rgba);
const FrameInfo *frame_recent(const u32 **rgba); /* the newest completed thumbnail, every frame (live_agent_tap.c) */
const FrameInfo *frame_diag_recent(int age, const u32 **rgba); /* the last 16 frames, every one; age 0 the newest */
const FrameInfo *frame_diag_recent_at(u32 vb, int dir, const u32 **rgba); /* the one at vb; dir -1, 1: next to it */
int frame_history_count(void);
void frame_history_hold(int on); /* keep the selected F6 timeline stable during live play */
size_t frame_history_bytes(void);
int frame_history_save(int age, const char *bmp, const char *rec, const char *header, int *recorded);
void frame_history_fields(int age);
void frame_gpu_reset(void);
void frame_diag_gpu(void);
int frame_gpu_peek(int slot, u32 *rgba);
int frame_gpu_poll(int *submitted, u32 *rgba);
void frame_gpu_release(void);
int gfx_try_lock(void);
int frame_read_bmp(const char *path, u32 *rgba);
void frame_metrics(struct Json *j, const FrameInfo *info, u32 source, const u32 **pix);
int frame_write_bmp(const char *path, const u32 *rgba, u32 w, u32 h);
#ifdef __cplusplus
}
#endif
#endif
