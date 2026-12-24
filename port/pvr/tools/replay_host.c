/* Standalone host for the PVR tool, using the base's headless device and frame target.
 * Nearest existing: port/runtime/console_dc.c - depends on the game runtime and its entry point. */
#include <stdlib.h>
#include "pvr_fcap.h"
#include "platform.h"
#include "prof.h"
#include "play_stats.h"
#include "host.h"
#include "frame_cost.h"
#include "show_count.h"
#include "audio_stems.h"
#include "netplay_ui.h"
#include "renderdoc_cap.h"
#include "perf.h"
#include "scrub_pick.h"
#include "wide_check.h"

const PortConsole port_console = {
    "dreamcast", "Dreamcast", "pvr_gpu_replay", "DCTA v1", 640u, 480u, 60u, PORT_CONSOLE_FCAP, 0, NULL,
};

int pvr_replay_device(int warp)
{
    IDXGIFactory2 *factory = NULL;
    int ok;
    g_gfx.headless = 1;
    g_gfx.warp = warp;
    if (FAILED(CreateDXGIFactory2(0, &IID_IDXGIFactory2, (void **)&factory))) return 0;
    ok = gfx_make_device(factory) && gfx_resize(640, 480);
    IDXGIFactory2_Release(factory);
    return ok;
}

int main(void)
{
    int argc = 0;
    char **argv = port_utf8_argv(&argc);
    return argv ? pvr_gpu_replay(argc, argv) : 1;
}

/* The executable has no guest, window, interpolation, settings or profiling session. */
int g_prof_on, g_perf_on, g_perf_frames, g_work_on;
int g_xcost, g_play_stats = -1;
u64 g_work_now[WC_N];
int console_capture_bmp(const char *path) { (void)path; return 0; }
int console_widens(void) { return 0; }
u32 port_vblank_count(void) { return g_gfx.frames; }
void port_exit(const char *why, int code) { fputs(why, stderr); exit(code); }
void port_vram_sync(void) {}
void hw_check_vram(u32 offset, u32 size) { (void)offset; (void)size; }
void port_extra_undo(void *p, u32 n, PortUndoFn fn) { (void)p; (void)n; (void)fn; }
int port_extra_drawing(void) { return 0; }
int extra_scene(void) { return 0; }
int extra_interp(void) { return 0; }
int extra_scene_mode(void) { return 0; }
int port_extra_thread_is_early(void) { return 0; }
void port_extra_thread_hold(void) {}
void port_extra_thread_rendered(void) {}
void gfx_lock(void) {}
void gfx_unlock(void) {}
int play_stats_loading(void) { return 0; }
void prof_gpu_begin(void) {}
void prof_gpu_end(void) {}
u64 prof_enter(int id) { (void)id; return 0; }
void prof_leave(u64 token) { (void)token; }
void prof_scene(u32 headers, u32 triangles) { (void)headers; (void)triangles; }
void perf_kit_timers(const char *const *names, int count) { (void)names; (void)count; }
u64 perf_timer_clock(void) { return 0; }
void perf_timer_add(int which, u64 began) { (void)which; (void)began; }
u64 xcost_now(void) { return 0; }
void xcost_add_slow(int part, u64 us) { (void)part; (void)us; }
void play_stats_draw_slow(int on) { (void)on; }
int host_headless(void) { return 1; }
const char *host_data_folder(void) { return "."; }
void host_notice(const char *utf8) { (void)utf8; }
int host_fixed_clock(void) { return 1; }
int audio_stem_preview(void) { return -1; }
void np_ui_present(void) {}
void np_ui_shutdown(void) {}
void rdc_pre_device_init(void) {}
void rdc_post_device_init(void *device) { (void)device; }
void rdc_frame_end(void) {}
void rewind_live_present(void) {} /* present.c: no rewind in the replay */
void rewind_live_close(void) {}
int rewind_preview_skip_draw(void) { return 0; }
void rewind_preview_unarmed(void) {}
int qa_step_skip_draw(void) { return 0; } /* no --step-ipc here: every render is drawn */
int gfx_capture_asked(void) { return 0; }
int port_menu_check_on(const char *setting) { (void)setting; return 0; }
int pad_style_option(const char *arg, const char *value) { (void)arg; (void)value; return 0; }
u32 pad_style_serial(void) { return 0; }
int pad_art_style(void) { return 0; }
void gfx_capture_extra(void) {}
void gfx_show(void) {}
int gfx_movie_on(void) { return 0; }
int gfx_edges_on(void) { return 0; }
void gfx_carry_edges(void) {}
void gfx_edges_release(void) {}
int console_present_option(const char *arg, const char *value) { (void)arg; (void)value; return 0; }
void console_present_over(void *back_buffer) { (void)back_buffer; }
void console_present_release(void) {}
int host_window_option(const char *arg, const char *value) { (void)arg; (void)value; return 0; }
int host_window_open(const char *title, unsigned *w, unsigned *h, int *fullscreen)
{
    (void)title; (void)w; (void)h; (void)fullscreen;
    return 0;
}
void *host_window_hwnd(void) { return NULL; }
void host_window_frame(void) {}
const char *host_window_state(void) { return "headless"; }
void pace_sleep_us(u64 us) { (void)us; }
void gfx_pump(void) {}
int gfx_on_present_thread(void) { return 0; }
void gfx_lock_waits(unsigned *n, unsigned long long *us) { *n = 0; *us = 0; }
void gfx_lock_report(double secs) { (void)secs; }
void show_count_used(void *latency) { (void)latency; }
int show_count_take(void *latency, unsigned wait) { (void)latency; (void)wait; return 0; }
long show_count_held(void) { return 0; }
int gfx_lock_wanted(void) { return 0; }
void play_stats_shown_slow(void) {}
/* No Scrubber: no frame is armed, so pvr_scrub.c records no draw. */
u32 g_perf_depth, g_perf_stack[PERF_DEPTH];
volatile int g_scrub_arm_next;
int g_scrub_pick_active, g_scrub_near_high;
void scrub_pick_begin_frame(u32 canvas_w, u32 canvas_h) { (void)canvas_w; (void)canvas_h; }
u32 scrub_pick_add_draw(const ScrubDrawInfo *info) { (void)info; return 0; }
int scrub_pick_begin_draw(u32 draw_id, ID3D11PixelShader *ps_pick) { (void)draw_id; (void)ps_pick; return 0; }
void scrub_pick_end_draw(void) {}
void scrub_pick_end_frame(void) {}
void scrub_pick_fail(const char *why) { (void)why; }
/* No --wide-check: g_wide_check stays 0, so pvr_draw.c and present.c never reach the detectors. */
int g_wide_check;
int wide_check_option(const char *arg, const char *value) { (void)arg; (void)value; return 0; }
void wide_check_draw(const WideDraw *d) { (void)d; }
void wide_check_object(u64 id, f32 x0, f32 y0, f32 x1, f32 y1, f32 z0, f32 z1, u32 verts)
{
    (void)id; (void)x0; (void)y0; (void)x1; (void)y1; (void)z0; (void)z1; (void)verts;
}
void wide_check_present(void) {}
void wide_check_d3d_scissor(f32 s[4]) { s[0] = s[1] = -1.0f; s[2] = s[3] = 1.0f; }
u64 wide_check_hash(const void *p, size_t n, u64 h) { (void)p; (void)n; return h; }
