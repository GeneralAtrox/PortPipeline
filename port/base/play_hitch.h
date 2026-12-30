/* Per-thread phase clocks. A display or audio worker cannot charge its
 * elapsed time to the game thread. Reuse existing counter pairs where possible.
 *
 * What a long tick or a long draw spent its time on is kept for the scene dump (perf/hitches.json): the 16 worst ticks
 * and 8 worst draws of the run, whatever came after them, and the last 64 of either. A loading screen's are kept too and
 * say so. */
#ifndef PLAY_HITCH_H
#define PLAY_HITCH_H
#include "base.h"
#ifdef __cplusplus
extern "C" {
#endif
/* What is in none of these is the game's own work: "cpu_other". The first five keep their numbers (sat_perf.c). */
enum {
    HT_PRESENT, HT_AUDIO, HT_INPUT, HT_FILE, HT_GPU, /* HT_GPU: a draw's time that no other GPU part covers */
    HT_GFX_LOCK, HT_SHADER, HT_TEX_UPLOAD, HT_READBACK, HT_HOST_UI, HT_STATE_IO, HT_COUNT
};
enum { HI_POLL, HI_EVENTS, HI_SCAN, HI_PADS, HI_SESSION, HI_GAMELOG, HI_RUMBLE, HI_COUNT };
#if defined(PVR_GPU_REPLAY) || defined(XBP_GPU_REPLAY) || defined(GC_GPU_REPLAY) || defined(XB_GPU_REPLAY)
#define HITCH_NONE 1 /* a renderer's replay tool links no play statistics */
#endif
#ifdef HITCH_NONE
static inline void hitch_input_end(int sub, u64 start) { (void)sub; (void)start; }
#define hitch_add(which, ticks) ((void)0)
static inline u64 hitch_begin(void) { return 0; }
static inline void hitch_end(int which, u64 start) { (void)which, (void)start; }
#else
extern __declspec(thread) u64 hitch_in_ticks[HI_COUNT];
void hitch_input_end(int sub, u64 start);
extern __declspec(thread) u64 hitch_ticks[HT_COUNT];
extern __declspec(thread) u32 hitch_calls[HT_COUNT]; /* how many (shaders made, textures sent) */
static inline void hitch_add(int which, u64 ticks) { hitch_ticks[which] += ticks, hitch_calls[which]++; }
u64 hitch_begin(void);
void hitch_end(int which, u64 start);
#endif
static inline void hitch_input_done(u64 start) { if (start) hitch_add(HT_INPUT, 0); }
/* play_stats.c's side. ticks and waited are QueryPerformanceCounter's, hz its rate. */
void hitch_tick(u64 ticks, u64 waited, u64 hz, u32 game_hz, int loading); /* a tick's whole time, the wait for its blank in it */
void hitch_reset(void);
void hitch_draw_begin(void);
void hitch_draw(u64 ticks, u64 hz, int charge); /* a draw ended; charge: its uncovered part is the GPU's */
void hitch_disc(u32 bytes);                     /* read from the disc, on any thread */

#define HITCH_MIN_US 25000u /* a tick and a half at 60 Hz (a slower game: a tick and a half of its own) */
enum { HITCH_TICKS = 16, HITCH_DRAWS = 8, HITCH_RECENT = 64, HITCH_BANDS = 7 };
typedef struct HitchRecord {
    u8 draw, loading;  /* 1: a draw, not a tick; 1: the game was loading */
    u32 vblank, wall_ms, us, wait_us; /* wall_ms: since the run's first tick */
    u32 disc_bytes, gaps;             /* read since the last tick; the sound's gaps so far */
    u32 input_us[HI_COUNT];
    u32 part_us[HT_COUNT], calls[HT_COUNT];
} HitchRecord;
typedef struct HitchLog {
    HitchRecord ticks[HITCH_TICKS], draws[HITCH_DRAWS], recent[HITCH_RECENT]; /* the worst first; recent: the oldest first */
    u32 tick_n, draw_n, recent_n, seen; /* seen: long ones in all */
    u32 bands[HITCH_BANDS];             /* ticks up to 16.7, 25, 50, 100, 250, 1000 ms and over */
    double input_total_ms[HI_COUNT];
    double total_ms[HT_COUNT], ticks_ms;
} HitchLog;
const char *hitch_name(int which);              /* "present" ... ; HT_COUNT: "cpu_other" */
u32 hitch_other_us(const HitchRecord *r);       /* in none of the parts nor the wait */
int hitch_top(const HitchRecord *r);            /* the largest part, HT_COUNT for the game's own work */
void hitch_snapshot(HitchLog *out);
/* play_hitch_json.c */
struct Json;
void hitch_json(struct Json *j, const HitchLog *h);         /* perf/hitches.json */
void hitch_summary_json(struct Json *j, const HitchLog *h); /* capture.json's "hitch_summary": an object */
int hitch_headline(const HitchLog *h, char *out, u32 cap);  /* one line on the worst tick; 0: none of 100 ms */
#ifdef __cplusplus
}
#endif
#endif
