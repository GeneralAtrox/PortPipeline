// cl /nologo /std:c++20 /EHsc /W4 /WX /DNOMINMAX /I"%BASE%" "%BASE%/tests/test_titlebar.cpp" ^
//   "%BASE%/host_bar.cpp" "%BASE%/host_bar_draw.cpp" user32.lib gdi32.lib comctl32.lib
#include <cstdio>
#include <cstdlib>
#include "host_bar.hpp"
#include "../host_menu.cpp"

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); std::exit(1); } } while (0)

static int opened, scrubs, copied, picked = -1;
static bool paused;
static host::SettingsTab page;
static const char *const slots[] = {"Slot 1", "Slot 2"};
static PortMenuItem items[] = {
    {"File", "&Restart", PORT_MENU_COMMAND},
    {"File", "&Save state", PORT_MENU_SUBMENU, nullptr, nullptr, nullptr, slots, nullptr, 2},
    {"File", "&Load state", PORT_MENU_SUBMENU, nullptr, nullptr, nullptr, slots, nullptr, 2},
    {"Game", "Extra", PORT_MENU_COMMAND},
    {"Display", "Extra", PORT_MENU_COMMAND}
};

extern "C" {
const PortConsole port_console{"test", "test", "test", "1", 320, 240, 60, PORT_CONSOLE_ONLINE, 0, nullptr};
void game_log_line(const char *, ...) {}
void port_log(const char *, ...) {}
void port_log_early(const char *, ...) {}
void save_state_labels() {}
void host_open_online() { ++opened; }
void audio_hold(int, int) {}
void input_kbm_menu_open(int) {}
int input_kbm_capture_wanted() { return 0; }
void rewind_request(int visual) { CHECK(visual); ++scrubs; }
}

namespace bar {
void pop_make() {}
void pop_show(bool) {}
}

namespace host {
void agent_menu_append(void *) {}
void agent_menu_sync() {}
bool agent_menu_command(unsigned) { return false; }
int agent_pill(wchar_t *, unsigned) { return 0; }
const PortMenuItem *menu_extras(unsigned *n) { *n = 5; return items; }
const char *menu_description(unsigned) { return nullptr; }
void *menu_tagged_popup(unsigned) { return nullptr; }
void menu_tagged_sync(void *, void *) {}
bool menu_tagged_command(unsigned) { return false; }
void menu_extra_apply(unsigned i, unsigned) { picked = static_cast<int>(i); }
const char *online_locked() { return nullptr; }
void toggle_pause() { paused = !paused; }
bool manual_pause() { return paused; }
bool window_fullscreen() { return false; }
void window_set_fullscreen(bool) {}
void controls_request(SettingsTab tab) { page = tab; }
bool controls_wanted() { return false; }
bool mouse_kept() { return false; }
void mouse_capture_sync() {}
void counter_text(wchar_t *, wchar_t *, bool *) {}
void counter_attach(void *, void *) {}
void copy_button_attach(void *, void *) {}
void copy_button_tip(void *, const void *) {}
bool counter_message(void *, unsigned, uintptr_t, intptr_t, intptr_t *) { return false; }
bool copy_button_message(void *, unsigned msg, uintptr_t wp, intptr_t, intptr_t *)
{
    if (msg != WM_COMMAND || wp != kCopyAgentPrompt) return false;
    ++copied;
    return true;
}
}

static void dispatch(int part)
{
    bar::act(part);
    MSG m{};
    CHECK(PeekMessageW(&m, g_hwnd, WM_COMMAND, WM_COMMAND, PM_REMOVE));
    DispatchMessageW(&m);
}

int main()
{
    HWND hwnd = CreateWindowExW(0, L"STATIC", L"Test", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    CHECK(hwnd);
    host::menu_attach(hwnd);
    CHECK(GetMenuItemCount(g_menu) == 2);
    bar::Level app, settings;
    app.m = GetSubMenu(g_menu, 0);
    settings.m = GetSubMenu(g_menu, 1);
    bar::read_menu(app, 96);
    bar::read_menu(settings, 96);
    CHECK(app.items.size() == 8 && app.items[0].label == L"Pause" && app.items[1].label == L"Restart");
    CHECK(app.items[2].sep && app.items[3].label == L"Save state" && app.items[4].label == L"Load state");
    CHECK(GetMenuItemCount(app.items[3].sub) == 2 && GetMenuItemCount(app.items[4].sub) == 2);
    CHECK(app.items[5].label == L"Online" && !app.items[5].sub);
    command(app.items[5].id);
    CHECK(opened == 1);
    CHECK(app.items[6].sep && app.items[7].label == L"Exit");
    command(app.items[0].id);
    CHECK(paused);
    command(app.items[0].id);
    CHECK(!paused);
    command(app.items[1].id);
    CHECK(picked == 0);
    CHECK(settings.items.size() == 3 && settings.items[0].label == L"Game" &&
          settings.items[1].label == L"Rendering" && settings.items[2].label == L"Inputs");
    page = host::SettingsTab::Inputs;
    for (int i = 0; i < 3; ++i) {
        command(settings.items[i].id);
        CHECK(page == static_cast<host::SettingsTab>(i));
    }
    bar::State state;
    state.title.assign(100, L'T');
    wcscpy_s(state.shown, L"144 fps");
    wcscpy_s(state.game, L"game 60/60");
    for (unsigned dpi : {96u, 144u, 192u}) for (int width : {320, 480, 960}) {
        bar::Layout l;
        bar::layout(g_menu, state, bar::px(dpi, width), dpi, &l);
        CHECK(l.label.size() == 2 && l.label[0] == L"App" && l.label[1] == L"Settings");
        CHECK(l.titles[1].right <= l.scrub.left && l.scrub.right == l.copy.left && l.copy.right <= l.min.left);
        auto hit = [&](RECT r) { return bar::hit(l, (r.left + r.right) / 2, l.h / 2); };
        CHECK(hit(l.titles[0]) == 0 && hit(l.titles[1]) == 1);
        CHECK(hit(l.scrub) == bar::kScrub && hit(l.copy) == bar::kCopy);
    }
    dispatch(bar::kScrub);
    dispatch(bar::kCopy);
    CHECK(scrubs == 1 && copied == 1);
    CHECK(DestroyWindow(hwnd));
    CHECK(DestroyMenu(g_menu));
    std::puts("PASS: App, Settings, tab dispatch, Scrub and Copy at three sizes and three DPIs");
}
