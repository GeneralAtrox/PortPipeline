/* The kit's live keys and readout (private to xbp_pace_kit.h). Installed for a title with a tick_rate setting or when
 * --xbox-readout is given; else no key is taken and nothing here runs. A key the game's own keyboard layout binds stays
 * the game's (host_console_key); the kit's layout binds neither C nor V (X is the pad's B).
 *   F7  the tick rate (xbp_rate_toggle.h)
 *   C   the GPU vertex path on or off (--xbox-gpu-vertex), at the next tick boundary; a draw's vertex stage is chosen per
 *       draw and the GPU side makes its resources on first use, so a switch between ticks changes no state but the path
 *   V   the readout on or off (--xbox-readout on|off, default off): one line over the picture, refreshed twice a second:
 *       ticks a second (measured and the setting), GPU vertex on/off, pictures shown a second (repeats too: the frame-rate
 *       cap) and new ones (one a tick), make time p50/p99 over the
 *       last 3 s from play_stats' own make time (play_window.c), "OVER" when p99 is over the bar for the tick rate.
 * Each F7 or C switch logs the stretch that ended (play_window_stretch), so a session's game log gives a per-mode table. */
#ifndef XBP_READOUT_H
#define XBP_READOUT_H
#include "play_window.h"
double gfx_presented_fps(void);
extern int xbp_gv_live; /* xbp_d3d_gv_gpu.h: -1 the command line's choice, else the live one */
int xbp_gv_on(void);
static volatile LONG s_gv_req, s_ro_req;
static int s_ro_on = -1, s_keys;
static u32 s_ro_ticks;
static u64 s_ro_last, s_ro_t0;

static u32 rate_hz_now(void) { return xbp_rate_hz ? (s_rate_on ? xbp_rate_hz : xbp_rate_hz / 2u) : s_rate_on ? 60u : 0u; }
static double rate_bar(void) { u32 hz = rate_hz_now(); return 1000.0 / (hz ? hz : 60u); }

static void mode_label(char *out, size_t cap)
{
    u32 hz = rate_hz_now();
    if (hz) snprintf(out, cap, "at %u ticks a second, GPU vertex %s", hz, xbp_gv_on() ? "on" : "off");
    else snprintf(out, cap, "at the title's own rate, GPU vertex %s", xbp_gv_on() ? "on" : "off");
}

static void stretch_end(void) { char m[96]; mode_label(m, sizeof m); play_window_stretch(m, rate_bar()); }

static int kit_key(int scancode, int down)
{
    if (scancode == 6 /* SDL_SCANCODE_C */) {
        if (down) InterlockedExchange(&s_gv_req, 1), game_log_line("shortcut: C (GPU vertex)");
        return 1;
    }
    if (scancode == 25 /* SDL_SCANCODE_V */) {
        if (down) InterlockedExchange(&s_ro_req, 1);
        return 1;
    }
    return xbp_rate_hz ? rate_key(scancode, down) : 0;
}

static void xbp_readout_tick(u32 frame)
{
    static int gv_opt = -2, gv_seen = -1;
    if (gv_opt == -2) gv_opt = port_option_find("gpu-vertex");
    if (gv_opt >= 0 && port_option_picks(gv_opt) && port_option_at(gv_opt) != gv_seen) { /* the menu's pick, at once */
        if (gv_seen >= 0 && xbp_gv_on() != port_option_at(gv_opt)) InterlockedExchange(&s_gv_req, 1);
        gv_seen = port_option_at(gv_opt);
    }
    if (!s_keys && !s_gv_req) return;
    s_ro_ticks++;
    if (InterlockedExchange(&s_gv_req, 0)) {
        stretch_end();
        xbp_gv_live = !xbp_gv_on();
        game_log_line("GPU vertex %s from tick %u", xbp_gv_live ? "on" : "off", frame);
        if (!host_fixed_clock()) host_notice(xbp_gv_live ? "GPU vertex on" : "GPU vertex off");
    }
    if (InterlockedExchange(&s_ro_req, 0)) {
        s_ro_on = s_ro_on <= 0;
        game_log_line("shortcut: V (readout %s)", s_ro_on ? "on" : "off");
        if (!s_ro_on && !host_fixed_clock()) host_notice("Readout off");
    }
    if (!host_fixed_clock()) play_window_fast(port_speed() != 1u); /* fast forward is not play: left out */
    u64 now = GetTickCount64();
    if (!s_ro_t0) s_ro_t0 = now;
    if (s_ro_on <= 0 || host_fixed_clock() || now - s_ro_last < 500u) return;
    double fps, p50, p99, secs = (now - s_ro_t0) / 1000.0, bar = rate_bar();
    char text[200], set[24] = "own rate";
    if (rate_hz_now()) snprintf(set, sizeof set, "set %u", rate_hz_now());
    play_window_recent(3.0, &fps, &p50, &p99);
    snprintf(text, sizeof text, "%.0f ticks/s (%s)   GPU vertex %s   pictures %.0f/s shown, %.0f/s new   frame p50 %.1f  p99 %.1f ms "
             "(bar %.1f)%s", secs > 0.0 ? s_ro_ticks / secs : 0.0, set, xbp_gv_on() ? "on" : "off", gfx_presented_fps(), fps, p50,
             p99, bar, p99 > bar ? "  OVER" : "");
    if (port_speed() != 1u) snprintf(text, sizeof text, "fast forward: not counted in the frame times");
    host_notice(text);
    s_ro_last = now, s_ro_t0 = now, s_ro_ticks = 0;
}

static int readout_option(const char *arg, const char *value)
{
    if (strcmp(arg, "--xbox-readout")) return 0;
    s_ro_on = !strcmp(value, "on"), s_keys = 1;
    return 2;
}
#endif
