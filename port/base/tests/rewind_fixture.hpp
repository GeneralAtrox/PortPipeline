// In-memory save provider and CPU frame source. Link real rewind.c and frame_diag.c.
#pragma once
#include "present.h"
#include "save_state.h"
#include "frame_diag.h"
#include "scene_json.h"
constexpr u32 hz = 60;
constexpr size_t mib = 1u << 20;
static u32 now, restored, captures, live, resets, gpu_releases;
static size_t payload = mib;
static bool have_diffs, gpu_pending;
struct SaveStateIn { u32 vb; };

extern "C" {
// No GPU picking or interactive preview in these in-memory fixtures.
volatile int g_scrub_arm_next;
int g_scrub_replaying;
void scrub_pick_close() {}
int scrub_pick_option(const char *, const char *) { return 0; }
int scrub_pick_hold() { return 0; }
void scrub_pick_headless_select() {}
int rewind_preview_pending() { return 0; }
void rewind_preview_select(int, u32) {}
int rewind_preview_shot(const char *) { return 0; }
void rewind_preview_from_pause() {}
volatile long save_state_pending;
u32 port_vblank_count() { return now; }
int host_fixed_clock() { return 0; }
int host_headless() { return 1; }
const char *host_online_locked() { return nullptr; }
void host_notice(const char *) { CHECK(false); }
int input_bind_held(unsigned, const HostPad *) { return 0; }
void rewind_modal(const char *) {}
void np_ui_modal(const char *) {}
GfxState g_gfx;
u64 port_log_offset() { return 0; }
f32 port_widescreen() { return 1; }
void frame_gpu_reset() { ++resets; gpu_pending = false; }
void frame_gpu_release() { ++gpu_releases; }
int frame_gpu_poll(int *slot, u32 *rgba)
{
    *slot = 0;
    if (!gpu_pending) { gpu_pending = true; return -1; }
    rgba[0] = 0xff123456;
    return 0; // read the preceding submission before reusing the slot
}
int frame_gpu_peek(int, u32 *) { return 0; }
void play_stats_snapshot(PlaySnapshot *) {}
void gfx_lock_snapshot(LockSnapshot *) {}
void audio_out_snapshot(SoundSnapshot *) {}
void scene_values_capture(SceneValues *) {}
void scene_values_select(const SceneValues *) {}
int session_write_prefix(const char *, const char *, const SessionCursor *, u32) { return 0; }
int frame_write_bmp(const char *, const u32 *, u32, u32) { return 0; }
int frame_read_bmp(const char *, u32 *) { return 0; }
void frame_metrics(Json *, const FrameInfo *, u32, const u32 **pixels)
{
    have_diffs = pixels[0] && pixels[5] && pixels[15];
}
void session_cursor(SessionCursor *cursor) { cursor->reads = now; }
void session_truncate(const SessionCursor *cursor) { CHECK(cursor->reads == restored); }
int save_state_offered() { return 1; }
int save_state_rewind_capture(SaveStateStage *stage)
{
    ++captures;
    stage->size = now;
    return 1;
}
SaveStateIn *save_state_rewind_pack(const SaveStateStage *stage, size_t *bytes)
{
    ++live;
    *bytes = payload;
    return new SaveStateIn{stage->size};
}
void save_state_free(SaveStateIn *p) { CHECK(live && p); --live; delete p; }
int save_state_apply(const SaveStateIn *p) { restored = p->vb; return 1; }
}
