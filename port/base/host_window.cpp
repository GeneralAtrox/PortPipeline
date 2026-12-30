// SDL3 window, display sizing and event delivery on the window thread.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "host.h"
#include "level_edit.h"
#include "rewind.h"
#include "netplay_ui.h"
#include "present.h"
#include "game_log.h"
#include "host_internal.hpp"
#include "host_place.h"
#include "controls.hpp"
#include "audio_stems.h"
#include "play_hitch.h"
#include "input_priv.h"
void (*host_game_key)(int, int);
namespace host { bool pause_locked(); }
extern "C" void gfx_present_resume(void);
namespace {
int base_w() { return port_console.native_w && port_console.native_h ? static_cast<int>(port_console.native_w) : 640; }
int base_h() { return port_console.native_w && port_console.native_h ? static_cast<int>(port_console.native_h) : 480; }
SDL_Window *g_window;
std::string g_title;
bool g_windowed, g_fit, g_paused, g_manual, g_focus;
int g_scale, g_win_w, g_win_h; // --window Nx or WxH (zero for fit)
host::Prefs g_prefs = [] { // Launcher defaults precede host_window_option's command-line overrides.
    host::Prefs prefs;
    char v[6]{};
    if (GetEnvironmentVariableA("PHANGRADE_FPS_COUNTER", v, sizeof v) < sizeof v && *v)
        prefs.fps_counter = std::strcmp(v, "0") && _stricmp(v, "off") && _stricmp(v, "false");
    return prefs;
}();
unsigned g_frames, g_count_blanks; // frames shown and port_vblank_count() since g_count_start (frame_counter)
Uint64 g_count_start;
bool parse_size(const char *v, int *w, int *h)
{
    char *end;
    unsigned long x = std::strtoul(v, &end, 10);
    if (*end != 'x' && *end != 'X') return false;
    unsigned long y = std::strtoul(end + 1, &end, 10);
    if (*end || x < 64 || y < 48 || x > 16384 || y > 16384) return false;
    *w = static_cast<int>(x);
    *h = static_cast<int>(y);
    return true;
}
PlaceRect work_area(HWND hwnd)
{
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    if (hwnd && GetMonitorInfo(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi))
        return {mi.rcWork.left, mi.rcWork.top, mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top};
    SDL_DisplayID display = g_window ? SDL_GetDisplayForWindow(g_window) : SDL_GetPrimaryDisplay();
    SDL_Rect r{0, 0, 1280, 960};
    if (!SDL_GetDisplayUsableBounds(display, &r)) port_log("host: no usable display area: %s\n", SDL_GetError());
    return {r.x, r.y, r.w, r.h};
}
void chrome_size(HWND hwnd, int *cw, int *ch)
{
    RECT o{}, c{};
    *cw = *ch = 0;
    if (!hwnd || !GetWindowRect(hwnd, &o) || !GetClientRect(hwnd, &c)) return;
    *cw = (o.right - o.left) - (c.right - c.left);
    *ch = (o.bottom - o.top) - (c.bottom - c.top);
}
void client_size(PlaceRect area, int cw, int ch, int *w, int *h)
{
    if (g_win_w) {
        *w = g_win_w;
        *h = g_win_h;
    } else {
        int most = place_fit_scale(area, cw, ch, base_w(), base_h());
        int n = g_fit || g_scale > most ? most : g_scale;
        if (n < 1) n = 1;
        *w = base_w() * n;
        *h = base_h() * n;
    }
    place_client(area, cw, ch, w, h);
}
void place_window(bool restore = false)
{
    HWND hwnd = static_cast<HWND>(host_window_hwnd());
    if (hwnd && IsZoomed(hwnd)) { if (!restore) return; ShowWindow(hwnd, SW_RESTORE); }
    int cw, ch, x, y, w = 0, h = 0;
    for (int pass = 0; pass < 2; pass++) {
        chrome_size(hwnd, &cw, &ch);
        client_size(work_area(hwnd), cw, ch, &w, &h);
        if (!host::bar_size(hwnd, w + cw, h + ch)) SDL_SetWindowSize(g_window, w, h); // the bar's frame is not SDL's
        SDL_SyncWindow(g_window);
    }
    chrome_size(hwnd, &cw, &ch);
    place_origin(work_area(hwnd), w + cw, h + ch, &x, &y);
    if (hwnd) SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    else SDL_SetWindowPosition(g_window, x, y);
    SDL_SyncWindow(g_window);
}
std::string window_setting()
{
    if (!g_windowed) return "full";
    if (g_fit) return "fit";
    if (g_scale) return std::to_string(g_scale) + "x";
    return std::to_string(g_win_w) + "x" + std::to_string(g_win_h);
}
void set_title(const char *extra)
{
    std::string t = g_title;
    for (const char *x : {extra, port_speed_label()}) if (x && *x) t += std::string(" - ") + x; // then fast forward's (speed.c)
    SDL_SetWindowTitle(g_window, t.c_str());
}
char g_extra[2][96];
volatile LONG g_extra_at, g_extra_gen;
LONG g_extra_shown, g_speed_shown; // and fast forward's label's (speed.c port_speed_gen)
volatile DWORD g_pump_thread; // the window's thread, the one in gfx_pump
const char *title_extra(void) { return g_extra[g_extra_at]; }
// Focus returning must never cancel a pause requested through App.
void sync_pause()
{
    bool on = g_manual || g_focus;
    if (g_paused == on) return;
    controls::release();
    input_kbm_menu_open(on || host::controls_wanted());
    audio_hold(AUDIO_PAUSE, on);
    g_paused = on;
    set_title(on ? "paused" : title_extra());
    port_log("host: %s\n", on ? "paused" : "resumed");
}
void handle(const SDL_Event &e) {
    if (controls::event(e)) return;
    if (host_game_key && (e.type == SDL_EVENT_WINDOW_FOCUS_LOST || e.type == SDL_EVENT_WINDOW_FOCUS_GAINED))
        host_game_key(0, e.type == SDL_EVENT_WINDOW_FOCUS_GAINED);
    if (host_game_key && (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) && e.key.scancode &&
        !e.key.repeat && !host_scene_paused() && !input_kbm_menu_is_open() && !host_text_active() && !host::controls_wanted())
        host_game_key(e.key.scancode, e.type == SDL_EVENT_KEY_DOWN);
    switch (e.type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        game_log_line("window: close requested (the user closed the window)");
        port_exit("the window was closed", 0);
        break;
    case SDL_EVENT_WINDOW_MINIMIZED: game_log_line("window: minimized"); gfx_present_resume(); break;
    case SDL_EVENT_WINDOW_RESTORED: game_log_line("window: restored"); gfx_present_resume(); break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        if (e.window.data1 > 0 && e.window.data2 > 0) {
            auto w = static_cast<unsigned>(e.window.data1), h = static_cast<unsigned>(e.window.data2);
            gfx_lock();
            if (!g_gfx.frame || w != g_gfx.client_w || h != g_gfx.client_h) {
                game_log_line("window: resized, output %ux%u", w, h);
                host::output_resize(w, h);
            }
            gfx_unlock();
        }
        break;
    case SDL_EVENT_KEY_DOWN:
        host_text_key(static_cast<int>(e.key.key), static_cast<int>(e.key.mod)); // a console's own text field (host_text.cpp)
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: case SDL_EVENT_MOUSE_MOTION: case SDL_EVENT_MOUSE_WHEEL:
    case SDL_EVENT_TEXT_INPUT: host::mouse_event(e); break; // the mouse, and the game's typing (host_mouse.cpp)
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        gfx_present_resume();
        input_kbm_focus_lost(), controls::release();
        host::mouse_capture_sync(); // lets go of the pointer
        port_log("host: window lost the focus (the keyboard is not read)\n");
        game_log_line("window: lost the focus (the keyboard is not read)");
        if (g_prefs.mute_unfocused) audio_set_volume(audio_volume(), 1);
        g_focus = g_prefs.pause_unfocused && !host::online_locked();
        sync_pause();
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        gfx_present_resume();
        port_log("host: window focused\n");
        input_kbm_focus_gained();
        host::mouse_capture_sync();
        game_log_line("window: focused");
        audio_set_volume(audio_volume(), 0);
        g_focus = false;
        sync_pause();
        break;
    default: break;
    }
}
bool on_off(const char *value) { return std::strcmp(value, "off") != 0 && std::strcmp(value, "0") != 0; }
} // namespace
namespace host {
bool manual_pause() { return g_manual; }
void toggle_pause()
{
    if (!g_manual && pause_locked()) return;
    g_manual = !g_manual;
    sync_pause();
}
Prefs &prefs() { return g_prefs; }
void window_replace() { if (g_window && g_windowed) place_window(); }
bool window_fullscreen() { return g_window && !g_windowed; }
SDL_Window *window() { return g_window; }
std::string window_size_setting() { return window_setting(); }
void window_set_fullscreen(bool on)
{
    if (!SDL_SetWindowFullscreen(g_window, on)) {
        port_log("host: full screen %s failed: %s\n", on ? "on" : "off", SDL_GetError());
        return;
    }
    g_windowed = !on;
    menu_show(!on);
    if (!on) place_window();
    resolution_apply();
    port_log("host: %s\n", on ? "full screen" : "windowed");
    game_log_line("window: %s", on ? "full screen" : "windowed");
    settings_set("window", window_setting());
}
void window_set_size(const std::string &value)
{
    if (!g_windowed || !host_window_option("--window", value.c_str())) return;
    place_window(true); // a size picked: a maximised window is restored to it
    settings_set("window", window_setting());
}
void mouse_capture_sync()
{
    if (!g_window) return;
    bool want = host::mouse_capture_want(g_window); // the layout's, or the game's look (host_mouse.cpp)
    if (want != SDL_GetWindowRelativeMouseMode(g_window)) SDL_SetWindowRelativeMouseMode(g_window, want);
}
} // namespace host
extern "C" int host_window_option(const char *arg, const char *value)
{
    if (int n = input_axis_option(arg, value)) return n;
    if (int n = controls::option(arg, value)) return n;
    if (int n = level_edit_option(arg, value)) return n; // --level-edit-* (level_edit.cpp)
    if (int n = host::window_options(arg, value)) return n; // --menu-bar (host_bar.cpp), --fullscreen-mode (host_resolution.cpp)
    if (!value) return 0;
    bool *pref = !std::strcmp(arg, "--fps-counter")       ? &g_prefs.fps_counter
                 : !std::strcmp(arg, "--pause-unfocused") ? &g_prefs.pause_unfocused
                 : !std::strcmp(arg, "--mute-unfocused")  ? &g_prefs.mute_unfocused
                                                          : nullptr;
    if (pref) return *pref = on_off(value), 2;
    if (std::strcmp(arg, "--window")) return 0;
    if (!std::strcmp(value, "full")) return g_windowed = false, 2;
    char *end;
    long n = std::strtol(value, &end, 10);
    bool fit = !std::strcmp(value, "fit"), scale = (*end == 'x' || *end == 'X') && !end[1] && n >= 1 && n <= 16;
    if (fit || scale) g_win_w = g_win_h = 0;
    else if (!parse_size(value, &g_win_w, &g_win_h)) return 0;
    g_fit = fit;
    g_scale = scale ? static_cast<int>(n) : 0;
    g_windowed = true;
    return 2;
}
extern "C" int host_window_open(const char *title, unsigned *w, unsigned *h, int *fullscreen)
{
    host_app_identity(title); // the game's name for the taskbar and the window class (host_app_name.cpp)
    // Automated runs neither take focus nor read background input.
    const bool take_focus = input_live() != 0;
    SDL_SetHintWithPriority(SDL_HINT_AUTO_UPDATE_JOYSTICKS, "0", SDL_HINT_OVERRIDE);
    SDL_SetHintWithPriority(SDL_HINT_AUTO_UPDATE_SENSORS, "0", SDL_HINT_OVERRIDE);
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, take_focus ? "1" : "0");
    SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, take_focus ? "1" : "0");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        port_log("host: SDL_Init failed: %s\n", SDL_GetError());
        return 0;
    }
    const SDL_DisplayMode *mode = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
    if (!g_win_w && !g_scale) g_fit = true; // full screen leaves for the fit window
    int first_w = 0, first_h = 0; // place_window settles the size once the chrome is known
    client_size(work_area(nullptr), 0, 0, &first_w, &first_h);
    g_title = title;
    g_window = SDL_CreateWindow(title, first_w, first_h, SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_RESIZABLE |
                                                             (g_windowed ? 0 : SDL_WINDOW_FULLSCREEN) |
                                                             (take_focus ? 0 : SDL_WINDOW_NOT_FOCUSABLE));
    if (!g_window) {
        port_log("host: SDL_CreateWindow failed: %s\n", SDL_GetError());
        return 0;
    }
    if (take_focus) input_devices_init();
    controls::prepare_layout();
    host::menu_attach(host_window_hwnd());
    host::menu_show(g_windowed);
    if (g_windowed) place_window(); // the client area under the bar, the whole window inside the work area
    if (take_focus && !SDL_RaiseWindow(g_window)) port_log("host: could not raise the window: %s\n", SDL_GetError());
    SDL_GetWindowSizeInPixels(g_window, &first_w, &first_h);
    *w = static_cast<unsigned>(first_w), *h = static_cast<unsigned>(first_h);
    *fullscreen = !g_windowed;
    host::resolution_apply();
    g_count_start = SDL_GetTicks();
    if (mode)
        port_log("gfx: desktop %dx%d @ %.2f Hz, %s %dx%d\n", mode->w, mode->h, static_cast<double>(mode->refresh_rate),
                 g_windowed ? "window" : "full screen", first_w, first_h);
    return 1;
}
extern "C" void *host_window_hwnd(void)
{
    if (!g_window) return nullptr;
    return SDL_GetPointerProperty(SDL_GetWindowProperties(g_window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
}
static void frame_counter(void)
{
    Uint64 now = SDL_GetTicks();
    u32 blanks = port_vblank_count();
    if (now - g_count_start < 1000) return;
    double secs = static_cast<double>(now - g_count_start) / 1000.0;
    if (!g_paused) host::counter_show(g_prefs.fps_counter, g_frames / secs, (blanks - g_count_blanks) / secs, port_console.tick_hz);
    g_frames = 0, g_count_start = now, g_count_blanks = blanks;
}
extern "C" void host_window_frame(void) { ++g_frames; if (!gfx_on_present_thread()) frame_counter(); }
extern "C" const char *host_window_state(void)
{
    if (!g_window) return "no window";
    SDL_WindowFlags f = SDL_GetWindowFlags(g_window);
    if (f & SDL_WINDOW_MINIMIZED) return "minimized";
    if (f & SDL_WINDOW_OCCLUDED) return "covered";
    if (!(f & SDL_WINDOW_INPUT_FOCUS)) return "not focused";
    return (f & SDL_WINDOW_FULLSCREEN) ? "full screen" : "focused";
}
extern "C" void host_window_title_extra(const char *extra)
{
    LONG next = g_extra_at ^ 1;
    std::snprintf(g_extra[next], sizeof g_extra[next], "%s", extra ? extra : "");
    InterlockedExchange(&g_extra_at, next);
    LONG gen = InterlockedIncrement(&g_extra_gen);
    if (g_window && GetCurrentThreadId() == g_pump_thread && !g_paused) { g_extra_shown = gen; set_title(title_extra()); }
}
static void pump_events()
{
    input_axis_push();
    u64 started = hitch_begin();
    SDL_PumpEvents();
    hitch_input_end(HI_POLL, started);
    u64 events = hitch_begin();
    SDL_Event e;
    // Even with a backlog of motion events, close requests take effect this tick.
    int budget = 256;
    for (auto type : {SDL_EVENT_QUIT, SDL_EVENT_WINDOW_CLOSE_REQUESTED})
        if (SDL_PeepEvents(&e, 1, SDL_GETEVENT, type, type) > 0) --budget, handle(e);
    while (budget-- && SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) > 0) {
        input_axis_event(&e);
        if (rewind_live_event(&e) || np_ui_event(&e)) continue;
        host::bar_event(&e);
        handle(e);
    }
    hitch_input_end(HI_EVENTS, events);
    hitch_input_done(started);
    controls::tick();
    if (g_window && !np_ui_wanted()) host::bar_poll();
}
enum class Overlay { Scrub, Editor, Controls, Online };
static unsigned overlay_depth;
extern "C" int host_scene_paused(void) { return g_paused || overlay_depth != 0; }
static void run_modal(Overlay mode, const char *shot = nullptr)
{
    auto event = [](const void *ev) { handle(*static_cast<const SDL_Event *>(ev)); };
    if (audio_stem_preview() < 0) audio_hold(AUDIO_OVERLAY, 1);
    gfx_lock();
    gfx_present_resume(); // retire a deferred flip or pending retry before the modal owns the back buffer
    controls::release();
    if (!overlay_depth++) input_poll_modal(1);
    if (mode == Overlay::Controls) host::controls_run(g_window, event);
    else if (mode == Overlay::Scrub) rewind_ui(g_window, event, shot);
    else if (mode == Overlay::Online) np_ui_run(g_window, event, shot);
    else level_edit_run(g_window, event);
    if (!--overlay_depth) input_poll_modal(0);
    if (g_manual) host::redraw_paused();
    gfx_unlock();
    if (audio_stem_preview() < 0) audio_hold(AUDIO_OVERLAY, 0);
}
extern "C" void np_ui_modal(const char *shot) { run_modal(Overlay::Online, shot); }
extern "C" void rewind_modal(const char *shot) {
    if (!shot && rewind_online()) rewind_live_open();
    else run_modal(Overlay::Scrub, shot);
}
extern "C" void gfx_pump(void)
{
    if (gfx_batch_pump_later()) return;
    if (!g_window) { if (input_axis_active()) pump_events(); return; }
    g_pump_thread = GetCurrentThreadId();
    if (!g_paused && (g_extra_gen != g_extra_shown || port_speed_gen() != g_speed_shown))
        g_extra_shown = g_extra_gen, g_speed_shown = port_speed_gen(), set_title(title_extra());
    frame_counter();
    if (audio_stem_preview() < 0) host::modal_pump(pump_events);
    for (;;) {
        rewind_live_update();
        np_ui_status(g_window);
        if (np_ui_wanted() && !np_ui_playing()) run_modal(Overlay::Online);
        if (host::controls_wanted()) run_modal(Overlay::Controls);
        if (level_edit_wanted()) run_modal(Overlay::Editor);
        if (g_manual && (host::pause_locked() || rewind_scrub_paused())) host::toggle_pause();
        host::mouse_capture_sync();
        host::fullscreen_pump(SDL_GetWindowID(g_window));
        if (!g_paused) break;
        SDL_WaitEventTimeout(nullptr, 32); // pump directly so menu timers cannot lend the game a tick
        pump_events();
    }
}
extern "C" void gfx_pump_mine(void) { if (g_window && GetCurrentThreadId() == g_pump_thread) gfx_pump(); } // pace.c: a slow Game speed
