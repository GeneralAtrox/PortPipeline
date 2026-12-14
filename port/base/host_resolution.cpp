// Display > Resolution. Keep the desktop refresh rate. DXGI scales the chosen full-screen
// picture to the display, including console sizes the monitor cannot switch to.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <SDL3/SDL.h>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include "console.h"
#include "game_log.h"
#include "host.h"
#include "host_internal.hpp"
#include "present.h"

namespace {

constexpr UINT kFirst = 700;
constexpr UINT kDesktop = 0, kOriginal = 1;
struct Size { unsigned w, h; };
constexpr Size kSizes[] = {{}, {}, {1920, 1080}, {1280, 720}, {1024, 768}, {800, 600}, {640, 480}};
UINT g_full; // index, so Original stays distinct from a preset of the same size
HMENU g_menu;

Size picture(UINT i)
{
    return i == kOriginal ? Size{port_console.native_w, port_console.native_h} : kSizes[i];
}

std::string setting(UINT i, bool full)
{
    if (i == kDesktop) return full ? "desktop" : "fit";
    if (i == kOriginal) return full ? "original" : "1x";
    return std::to_string(kSizes[i].w) + "x" + std::to_string(kSizes[i].h);
}

// Older settings include a refresh rate. Match the dimensions alone. A custom size
// outside the menu falls back to Desktop without rewriting the user's file on load.
int resolution_option(const char *arg, const char *value)
{
    if (!value || std::strcmp(arg, "--fullscreen-mode")) return 0;
    if (!std::strcmp(value, "original")) g_full = kOriginal;
    else if (!std::strcmp(value, "desktop")) g_full = kDesktop;
    else {
        char *end;
        long w = std::strtol(value, &end, 10);
        if (w <= 0 || (*end != 'x' && *end != 'X')) return 0;
        long h = std::strtol(end + 1, &end, 10);
        if (h <= 0 || (*end && *end != '@')) return 0;
        g_full = kDesktop;
        for (UINT i = 2; i < std::size(kSizes); ++i)
            if (kSizes[i].w == static_cast<unsigned>(w) && kSizes[i].h == static_cast<unsigned>(h)) g_full = i;
    }
    return 2;
}

std::wstring dimensions(unsigned w, unsigned h)
{
    return w && h ? L" (" + std::to_wstring(w) + L"x" + std::to_wstring(h) + L")" : L"";
}

} // namespace

namespace host {

int window_options(const char *arg, const char *value)
{
    if (int n = bar_option(arg, value)) return n; // --menu-bar from an older settings file: ignored (host_bar.cpp)
    if (int n = mouse_option(arg, value)) return n; // --keep-pointer on|off (host_mouse.cpp)
    if (int n = fullscreen_option(arg, value)) return n; // --window-toggle (host_fullscreen.cpp)
    return resolution_option(arg, value);
}

int resolution_index()
{
    if (window_fullscreen()) return static_cast<int>(g_full);
    for (UINT i = 0; i < std::size(kSizes); ++i)
        if (window_size_setting() == setting(i, false)) return static_cast<int>(i);
    return -1;
}

const char *resolution_label(unsigned i)
{
    static const char *const labels[] = {"Desktop", "Original", "1920 x 1080", "1280 x 720", "1024 x 768", "800 x 600", "640 x 480"};
    static_assert(std::size(labels) == std::size(kSizes));
    return i < std::size(labels) ? labels[i] : nullptr;
}

void resolution_pick(unsigned i) { resolution_command(kFirst + i); }

void *resolution_menu()
{
    g_menu = CreatePopupMenu();
    return g_menu;
}

void resolution_sync()
{
    if (!g_menu) return;
    while (GetMenuItemCount(g_menu) > 0) DeleteMenu(g_menu, 0, MF_BYPOSITION);
    const SDL_DisplayMode *desk = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(window()));
    const bool full = window_fullscreen();
    const std::string current = full ? setting(g_full, true) : window_size_setting();
    for (UINT i = 0; i < std::size(kSizes); ++i) {
        Size s = picture(i);
        std::wstring label;
        if (i == kDesktop) {
            label = L"&Desktop";
            if (desk) label += dimensions(desk->w, desk->h);
        } else if (i == kOriginal) label = L"&Original" + dimensions(s.w, s.h);
        else label = std::to_wstring(s.w) + L" x " + std::to_wstring(s.h);
        UINT mark = current == setting(i, full) ? MF_CHECKED : 0u;
        AppendMenuW(g_menu, MF_STRING | mark, kFirst + i, label.c_str());
    }
}

// Also run when toggling full screen: a change of mode need not produce a pixel-size event.
void resolution_apply()
{
    const bool full = window_fullscreen();
    const bool original = full ? g_full == kOriginal : window_size_setting() == "1x";
    Size s = full ? picture(g_full) : original ? picture(kOriginal) : Size{};
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window(), &w, &h);
    gfx_lock();
    g_gfx.fullscreen = full;
    g_gfx.preset_w = s.w;
    g_gfx.preset_h = s.h;
    g_gfx.original = original;
    if (g_gfx.swap && w > 0 && h > 0) {
        output_resize(w, h);
        game_log_line("window: resolution %ux%u, frame %ux%u", g_gfx.out_w, g_gfx.out_h, g_gfx.frame_w, g_gfx.frame_h);
    }
    gfx_unlock();
}

bool resolution_command(unsigned id)
{
    if (id < kFirst || id - kFirst >= std::size(kSizes)) return false;
    UINT i = id - kFirst;
    if (window_fullscreen()) {
        g_full = i;
        settings_set("fullscreen-mode", setting(i, true));
    } else {
        window_set_size(setting(i, false));
    }
    resolution_apply();
    return true;
}

} // namespace host
