/* The Dreamcast's side of presenting (the frame target and the swap chain are the base's, base/present.c): a rendered
 * frame's movie, capture and per-frame services, the screen hold, and the base's hooks for the VMU panels. */
#include <string.h>
#include "gfx.h"
#include "port_addon.h"
#include "dc_addons.h"
#include "dc_net.h"
#include "host.h"
#include "platform.h"
#include "pvr.h"
#include "scene_dump.h"
#include "rewind_preview.h"
#include "game_log.h"
#include "prof.h"
#include "play_stats.h"
#include <intrin.h>

static int g_edges = PORT_BORDER_EDGES;
int gfx_edges_on(void) { return g_edges; }

/* The bars beside the screen, after a movie's picture is laid (gfx.h) */
static void frame_edges(void)
{
    if (gfx_movie_on()) gfx_black_bars(); /* everything outside a movie's screen is black (the user, 2026-11-13) */
    else if (g_edges && g_pvr_framed) gfx_carry_edges();
}

static void gfx_frame_done(void)
{
    u64 pt;
    if (!g_gfx.dev) return;
    if (dc_net_silent()) {
        if (g_scrub_replaying) rewind_preview_frame(port_vblank_count());
        g_gfx.frames++;
        return;
    }
    pt = prof_begin(PROF_DONE);
    gfx_lock();
    gfx_movie_draw();
    frame_edges();
    gfx_capture_frame(g_gfx.frames);
    gfx_unlock();
    port_menu_pick_poll(g_gfx.frames);
    game_log_poll(g_gfx.frames);
    scene_dump_poll(g_gfx.frames);
    g_gfx.frames++;
    prof_end(pt);
}

static int g_hold;
void gfx_hold(int on) { g_hold = on; }

static void gfx_show(void);
void gfx_present(void)
{
    if (g_hold) {
        gfx_pump();
        return;
    }
    g_play_by[1] = _ReturnAddress(); /* play_stats: who presented it */
    gfx_lock();
    gfx_frame_done();
    gfx_show();
    gfx_unlock();
}

static __declspec(noinline) void gfx_show(void)
{
    if (dc_net_silent()) return;
    u64 pt = prof_begin(PROF_PRESENT);
    g_play_by[0] = _ReturnAddress();
    gfx_lock();
    gfx_movie_check_shown(); /* --movie-check on */
    static int configured;
    if (!configured && !host_fixed_clock()) {
        gfx_present_nowait(gfx_present_nowait_wanted() ? 2 : 0);
        configured = 1;
    }
    /* The previous attempt consumed a display slot. Retire it before
     * asking for another when no presentation thread owns retries. */
    if (gfx_present_pending()) gfx_present_retry();
    present_show();
    play_stats_shown();
    gfx_unlock();
    prof_end(pt);
}

/* ---- the base's hooks (base/console.h "the presenter") ---- */
int console_present_option(const char *arg, const char *value)
{
    int n = gfx_vmu_option(arg, value);
    if (n) return n;
    if (pvr_pack_option(arg, value)) return 2;
    if (!strcmp(arg, "--border-edges") && value) {
        g_edges = strcmp(value, "off") != 0;
        return 2;
    }
    return gfx_capture_option(arg, value);
}

void console_present_over(void *back_buffer) { gfx_vmu_draw(back_buffer); }

void console_present_release(void)
{
    dc_display_release();
    gfx_vmu_release();
    gfx_movie_release();
}

int console_widens(void) { return port_addon_enabled("dc_display"); }
