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
void frame_diag_reset(void);
int frame_diag_latest(const char *path, u32 *frame);
void frame_diag_shutdown(void);
void frame_diag_truncate(u32 vb);
void frame_diag_json(struct Json *j, int age, const char *bmp);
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
