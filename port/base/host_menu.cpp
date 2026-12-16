// Shared menus and shortcuts for the Phangrade title bar. Commands update
// settings here. The game thread handles state changes at safe points.
#include "rewind.h"
#include <cstring>
#include <string>
#include <windows.h>
#include <commctrl.h>
#include "console.h"
#include "present.h"
#include "game_log.h"
#include "host.h"
#include "netplay_ui.h"
#include "host_internal.hpp"
#include "host_agent_menu.hpp"
#include "save_state.h"
#include <vector>

#if __has_include(<SDL3/SDL.h>) // The Win32 menu also builds standalone without the SDL host.

namespace host {
bool pause_locked()
{
    if (!online_locked()) return false;
    if (auto *room = np_current()) {
        // The worker assigns seats even while Pause stops publishing ticks.
        NpTelemetry t{};
        np_telemetry(room, &t);
        return !np_is_host(room) || t.peers || np_lobby_seats(room) != 1;
    }
    // A game's lobby may hold its session outside np_current until Start.
    NpNativeStatus lobby{};
    np_native_status(&lobby);
    return lobby.phase != NP_NATIVE_HOSTING || lobby.seats != 1;
}
}
#else
namespace host { bool pause_locked() { return online_locked() != nullptr; } }
#endif

namespace {

enum : UINT {
    kExtra = 1000,
    kPause = 312, kExit = 313,
    kOnline = 320,
};

HWND g_hwnd;
HMENU g_menu;
const PortMenuItem *g_extra; // the console's entries, then the game's (host_menu_extra.cpp)
unsigned g_extra_count;
std::vector<std::pair<HMENU, UINT>> g_extra_at; // each entry's popup and position, to grey it as available() says now

// A label: UTF-8, since a texture pack's is its folder name.
std::wstring wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? static_cast<size_t>(n - 1) : 0u, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    return w;
}

// The base supplies Restart first, followed by the state slots. Keep File
// as the registration key for existing games and scripted menu picks.
void append_file(HMENU m)
{
    g_extra_at.assign(g_extra_count, {});
    for (unsigned i = 0; i < g_extra_count; i++) {
        const PortMenuItem &e = g_extra[i];
        if (std::strcmp(e.menu, "File")) continue;
        if (i == 1) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        UINT grey = e.available && !e.available() ? MF_GRAYED : 0u;
        g_extra_at[i] = {m, static_cast<UINT>(GetMenuItemCount(m))};
        if (e.tag && e.kind == PORT_MENU_SUBMENU) { // the game's own list (host_menu_tagged.cpp)
            AppendMenuW(m, MF_POPUP | grey, reinterpret_cast<UINT_PTR>(host::menu_tagged_popup(i)), wide(e.label).c_str());
        } else if (e.kind == PORT_MENU_CHOICE || e.kind == PORT_MENU_SUBMENU) {
            HMENU sub = CreatePopupMenu();
            for (unsigned n = 0; n < e.n_choices; n++)
                AppendMenuW(sub, MF_STRING, kExtra + 16 * i + n, wide(e.choices[n]).c_str());
            AppendMenuW(m, MF_POPUP | grey, reinterpret_cast<UINT_PTR>(sub), wide(e.label).c_str());
        } else {
            auto label = wide(e.label);
            if (const char *hint = host::menu_description(i)) label += L"\n" + wide(hint);
            AppendMenuW(m, MF_STRING | grey, kExtra + 16 * i, label.c_str());
        }
    }
}

HMENU build_menu()
{
    HMENU menu = CreateMenu(), app = CreatePopupMenu(), settings = CreatePopupMenu();
    AppendMenuW(app, MF_STRING, kPause, L"&Pause");
    append_file(app);
    AppendMenuW(app, MF_STRING, kOnline, L"&Online");
    AppendMenuW(app, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(app, MF_STRING, kExit, L"E&xit\tAlt+F4");
    AppendMenuW(settings, MF_STRING, host::kGame, L"&Game");
    AppendMenuW(settings, MF_STRING, host::kRendering, L"&Rendering");
    AppendMenuW(settings, MF_STRING, host::kInputs, L"&Inputs");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(app), L"&App");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(settings), L"&Settings");
    host::agent_menu_append(menu); // --agent-tools on: &Tools (host_agent_menu.cpp)
    return menu;
}

void check(UINT id, bool on) { CheckMenuItem(g_menu, id, MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED)); }

// The marks follow the current state each time a menu opens.
void sync()
{
    check(kPause, host::manual_pause());
    EnableMenuItem(g_menu, kPause, MF_BYCOMMAND | (!host::manual_pause() && host::pause_locked() ? MF_GRAYED : MF_ENABLED));
    save_state_labels(); // each slot's time (save_state.c)
    host::agent_menu_sync();
    for (unsigned i = 0; i < g_extra_count; i++) {
        const PortMenuItem &e = g_extra[i];
        if (!g_extra_at[i].first) continue;
        if (e.available) // offered now? (a provider, an online match)
            EnableMenuItem(g_extra_at[i].first, g_extra_at[i].second, MF_BYPOSITION | (e.available() ? MF_ENABLED : MF_GRAYED));
        if (e.kind == PORT_MENU_SUBMENU && !e.tag && e.choices) // labels that change (the slots' times)
            for (unsigned n = 0; n < e.n_choices; n++)
                ModifyMenuW(g_menu, kExtra + 16 * i + n, MF_BYCOMMAND | MF_STRING, kExtra + 16 * i + n, wide(e.choices[n]).c_str());
        if (e.kind == PORT_MENU_CHOICE) {
            for (unsigned n = 0; n < e.n_choices; n++) check(kExtra + 16 * i + n, e.get() == static_cast<int>(n));
        } else if (e.kind == PORT_MENU_CHECK) {
            check(kExtra + 16 * i, e.get() != 0);
        }
    }
}

// A menu choice in words for the game log: "Settings > Rendering" (the labels without their & and shortcut text).
std::string menu_words(UINT id)
{
    if (id == host::kScrub) return "Scrub";
    auto plain = [](const wchar_t *w) {
        std::string s;
        for (; *w && *w != L'\t' && *w != L'\n'; w++)
            if (*w != L'&') s += *w < 0x80 ? static_cast<char>(*w) : '?';
        return s;
    };
    wchar_t text[128];
    for (int i = 0, n = GetMenuItemCount(g_menu); i < n; i++) {
        HMENU sub = GetSubMenu(g_menu, i);
        if (sub && GetMenuStringW(sub, id, text, 128, MF_BYCOMMAND) > 0) {
            std::string item = plain(text);
            if (GetMenuStringW(g_menu, static_cast<UINT>(i), text, 128, MF_BYPOSITION) > 0) item = plain(text) + " > " + item;
            return item;
        }
    }
    return "command " + std::to_string(id);
}

void command(UINT id)
{
    game_log_line("menu: %s", menu_words(id).c_str());
    if (id == kOnline) host_open_online();
    else if (id == kPause) {
        host::toggle_pause();
    } else if (id == kExit) {
        PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
    } else if (id == host::kMenuFullScreen) {
        host::window_set_fullscreen(!host::window_fullscreen());
    } else if (id == host::kScrub) {
        rewind_request(1);
    } else if (id == host::kGame || id == host::kRendering || id == host::kInputs) {
        host::controls_request(id == host::kGame ? host::SettingsTab::Game :
                               id == host::kRendering ? host::SettingsTab::Rendering : host::SettingsTab::Inputs);
    } else if (host::agent_menu_command(id)) { // Tools and the agents' pill (host_agent_menu.cpp)
    } else if (host::menu_tagged_command(id)) { // a game's list entry: queued for its next tick (host_menu_tagged.cpp)
    } else if (id >= kExtra && (id - kExtra) / 16 < g_extra_count) {
        host::menu_extra_apply((id - kExtra) / 16, (id - kExtra) % 16);
    }
}

LRESULT CALLBACK subclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR)
{
    intptr_t handled = 0;
    if (host::bar_message(hwnd, msg, wp, lp, &handled)) return handled; // the Phangrade title bar (host_bar.cpp)
    if (host::copy_button_message(hwnd, msg, wp, lp, &handled) || host::counter_message(hwnd, msg, wp, lp, &handled)) return handled;
    if (msg == WM_INITMENUPOPUP) {
        host::menu_tagged_sync(g_menu, reinterpret_cast<void *>(wp)); // a game's list that changed, built again
        sync();
    } else if (msg == WM_ENTERMENULOOP || msg == WM_EXITMENULOOP) {
        audio_hold(AUDIO_MENU, msg == WM_ENTERMENULOOP);
        input_kbm_menu_open(msg == WM_ENTERMENULOOP || host::manual_pause() || host::controls_wanted()); // the pointer is the player's while a menu is open (mouse steer)
        host::mouse_capture_sync();
    } else if (msg == WM_SYSKEYDOWN && wp >= 'A' && wp <= 'Z' && !(lp & (1 << 30)) && GetMenu(hwnd)) {
        // Alt+letter opens that menu. SDL translates no keys outside text input, so no WM_SYSCHAR comes to do it.
        DefWindowProcW(hwnd, WM_SYSCOMMAND, SC_KEYMENU, static_cast<LPARAM>(wp | 0x20));
        return 0;
    } else if (msg == WM_COMMAND && HIWORD(wp) == 0 && lp == 0) {
        command(LOWORD(wp));
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

} // namespace

namespace host {

void menu_attach(void *hwnd)
{
    g_hwnd = static_cast<HWND>(hwnd);
    if (!g_hwnd) return;
    g_extra = host::menu_extras(&g_extra_count);
    g_menu = build_menu();
    host::counter_attach(g_hwnd, g_menu);
    host::copy_button_attach(g_hwnd, g_menu);
    host::bar_attach(g_hwnd, g_menu);
    if (!SetWindowSubclass(g_hwnd, subclass, 1, 0)) port_log("host: no menu (the window subclass failed)\n");
}

void menu_show(bool on)
{
    if (!g_hwnd || !g_menu) return;
    SetMenu(g_hwnd, on && !bar_on() ? g_menu : nullptr); // the Phangrade title bar draws this menu itself
    DrawMenuBar(g_hwnd);
    bar_show(on);
}
} // namespace host

