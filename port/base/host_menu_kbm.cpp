// The game supplies the logical names and initial layout. Both the UI and event
// dispatch resolve bindings by physical scancode, including legacy named keys.
#include <SDL3/SDL.h>
#include <cctype>
#include <cstdio>
#include <cstring>
#include "controls.hpp"
#include "host.h"
#include "host_internal.hpp"
#include "host_agent_menu.hpp"
#include "rewind.h"
#include "save_state.h"
#include "game_log.h"

extern "C" int (*host_console_key)(int scancode, int down) = nullptr; // host.h

namespace controls {
namespace {
constexpr int altEnter = SDL_SCANCODE_COUNT;
struct Hotkey {
    const char *id, *label;
    int initial;
    int key = initial, mouse = 0;
};
Hotkey hot[Count] = {
    {"speed", "Fast forward", SDL_SCANCODE_TAB},
    {"rewind", "Rewind / scrub", SDL_SCANCODE_BACKSPACE},
    {"scrub", "Frame history", SDL_SCANCODE_F6},
    {"save", "Quick save", SDL_SCANCODE_F5},
    {"load", "Quick load", SDL_SCANCODE_F8},
    {"screenshot", "Screenshot", SDL_SCANCODE_F12},
    {"copy", "Copy agent prompt", SDL_SCANCODE_F9},
    {"menu", "Pause / menu", SDL_SCANCODE_ESCAPE},
    {"menu-alt", "Menu (alternate)", SDL_SCANCODE_F10},
    {"fullscreen", "Fullscreen", SDL_SCANCODE_F11},
    {"fullscreen-alt", "Fullscreen (alternate)", altEnter},
};
const char *const mouseNames[] = {"", "Left button", "Right button", "Middle button", "Wheel up", "Wheel down", "X1", "X2"};
std::string lower(std::string s)
{
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

unsigned source(int code)
{
    unsigned n = input_kbm_count();
    for (unsigned i = 0; i < n; ++i) if (input_kbm_code(i) == code) return i;
    return n;
}

int effective(Command cmd, bool mouse)
{
    int code = mouse ? hot[cmd].mouse : hot[cmd].key;
    // A game's own keys (including old F5, F8, Backspace and Esc assignments) take priority.
    return code && !input_kbm_get(source(code)) ? code : 0;
}

bool speedKey, speedMouse;
bool logicalLayout;
Settings migrated;
Uint64 speedUntil;
void speed_sync() { port_speed_key(speedKey || speedMouse || speedUntil); }

bool dispatch(int code, bool down)
{
    if (!code) return false;
    for (int i = 0; i < Count; ++i) {
        Command cmd = static_cast<Command>(i);
        if ((code < 0 ? hot[i].mouse : hot[i].key) != code || !effective(cmd, code < 0)) continue;
        if (cmd == Speed) {
            if (code == -4 || code == -5) speedUntil = SDL_GetTicks() + 120;
            else (code < 0 ? speedMouse : speedKey) = down;
            speed_sync();
        } else if (down) {
            game_log_line("shortcut: %s (%s)", source_name(code).c_str(), hot[i].label);
            switch (cmd) {
            case Rewind: rewind_key(); break;
            case Scrub: rewind_request(1); break;
            case Save: case Load: save_state_key(cmd == Load); break;
            case Copy: scene_dump_request(); break;
            case Screenshot: screenshot_request(); break;
            case Menu: case MenuAlt: host::bar_open(); break;
            case Fullscreen: case FullAlt: host::fullscreen_key(!host::window_fullscreen()); break;
            default: break;
            }
        }
        return true;
    }
    return false;
}
} // namespace

int option(const char *arg, const char *value)
{
    if (!value) return 0;
    if (!std::strcmp(arg, "--controls-layout")) {
        logicalLayout = !std::strcmp(value, "logical");
        return 2;
    }
    if (std::strncmp(arg, "--hotkey-", 9)) return 0;
    for (auto &h : hot) {
        if (std::strcmp(arg + 9, h.id)) continue;
        int key, mouse;
        if (sscanf_s(value, "%d,%d", &key, &mouse) == 2 && key >= 0 && key <= altEnter && mouse >= -7 && mouse <= 0)
            h.key = key, h.mouse = mouse;
        else port_log_early("controls: invalid shortcut %s\n", arg);
        return 2;
    }
    return 0;
}

int key_code(const SDL_Event &e)
{
    int code = e.key.scancode;
    if ((e.key.mod & SDL_KMOD_ALT) && (code == SDL_SCANCODE_RETURN || code == SDL_SCANCODE_KP_ENTER)) return altEnter;
    return code;
}

bool event(const SDL_Event &e)
{
    if (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) {
        bool down = e.type == SDL_EVENT_KEY_DOWN;
        if (down && (e.key.repeat || ((e.key.mod & SDL_KMOD_ALT) && e.key.scancode == SDL_SCANCODE_TAB))) return false;
        int code = key_code(e);
        if (down && host_text_active() && code != altEnter && (code < SDL_SCANCODE_F1 || code > SDL_SCANCODE_F12)) return false;
        if (down && host::agent_hotkey(e.key.scancode, e.key.mod)) return true; // Ctrl+Shift+A / S: local agents
        if (host_console_key && !input_kbm_get(source(code)) && host_console_key(code, down)) return true;
        if (!down && speedKey && (hot[Speed].key == e.key.scancode ||
            (hot[Speed].key == altEnter && (e.key.scancode == SDL_SCANCODE_RETURN || e.key.scancode == SDL_SCANCODE_KP_ENTER))))
            speedKey = false, speed_sync();
        return dispatch(code, down);
    }
    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        static const int codes[] = {0, -1, -3, -2, -6, -7};
        if (e.button.button <= SDL_BUTTON_X2) return dispatch(codes[e.button.button], e.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
    }
    return false;
}

bool wheel(int notches) { return dispatch(notches > 0 ? -4 : -5, true); }
void tick()
{
    if (speedUntil && SDL_GetTicks() >= speedUntil) speedUntil = 0, speed_sync();
    host::agent_tick(); // the agents' worker and pill (host_agent_menu.cpp)
}
void release() { speedKey = speedMouse = false; speedUntil = 0; speed_sync(); }

std::vector<Action> actions()
{
    std::vector<Action> rows;
    unsigned n = 0;
    const PortAction *pad = console_actions(&n);
    unsigned used = 0;
    for (unsigned i = 0; i < n && i < 32; ++i) {
        const char *name = pad[i].dflt;
        if (!_stricmp(name, "LS")) name = "L3";
        if (!_stricmp(name, "RS")) name = "R3";
        for (unsigned t = 1; t < input_kbm_target_count(); ++t) {
            if (_stricmp(input_kbm_target_name(t), name)) continue;
            used |= 1u << t;
            std::string label = pad[i].name;
            if (!_stricmp(label.c_str(), name)) label = input_kbm_target_label(t);
            else if (!label.empty()) label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
            rows.push_back({label, t, i});
            break;
        }
    }
    for (int i = 0; i < Count; i++) {
        unsigned p = i == Speed ? INPUT_BIND_SPEED : i == Rewind ? INPUT_BIND_REWIND : ~0u;
        rows.push_back({hot[i].label, 0, p, static_cast<Command>(i)});
    }
    for (unsigned t = 1; t < input_kbm_target_count(); ++t)
        if (!(used & (1u << t))) rows.push_back({input_kbm_target_label(t), t});
    return rows;
}

std::string source_name(int code)
{
    if (!code) return {};
    if (code < 0) return mouseNames[-code];
    if (code == altEnter) return "Alt + Enter";
    if (code == SDL_SCANCODE_RETURN) return "Enter";
    const char *name = SDL_GetScancodeName(static_cast<SDL_Scancode>(code));
    return *name ? name : "Key " + std::to_string(code);
}

std::string shortcut(Command cmd) { return source_name(effective(cmd, false)); }

bool uses_mouse(const Action &a, int code)
{
    return a.target ? (input_kbm_get(source(code)) & (1u << a.target)) != 0 : effective(a.cmd, true) == code;
}

std::string binding(const Action &a, bool mouse)
{
    if (!a.target) return source_name(effective(a.cmd, mouse));
    std::string text;
    for (unsigned i = 0; i < input_kbm_count(); i++) {
        int code = input_kbm_code(i);
        if (mouse == (code < 0) && (input_kbm_get(i) & (1u << a.target))) {
            if (!text.empty()) text += " / ";
            text += source_name(code);
        }
    }
    return text;
}

void clear(const Action &a)
{
    if (!a.target) { hot[a.cmd].key = 0; return; }
    for (unsigned i = 0; i < input_kbm_count(); i++)
        if (input_kbm_code(i) > 0 && (input_kbm_get(i) & (1u << a.target))) input_kbm_toggle(i, a.target);
}

std::string assign(const Action &a, int code)
{
    if (!code || code < -7 || code > altEnter) return "Unknown input";
    if (code == altEnter && a.target) return "Use a single key for game inputs.";
    if (code > 0) clear(a);
    unsigned slot = source(code);
    bool moved = input_kbm_get(slot) != 0;
    input_kbm_toggle(slot, 0);
    for (auto &h : hot) {
        int &bound = code < 0 ? h.mouse : h.key;
        if (bound == code) bound = 0, moved = true;
    }
    if (a.target) {
        if (slot == input_kbm_count()) {
            std::string key = "--kbm-sc-" + std::to_string(code);
            input_kbm_option(key.c_str(), input_kbm_target_name(a.target));
        } else input_kbm_toggle(slot, a.target);
    } else if (a.cmd != Count) {
        (code < 0 ? hot[a.cmd].mouse : hot[a.cmd].key) = code;
    }
    return source_name(code) + (a.label.empty() ? " cleared" : (moved ? " moved to " : " assigned to ") + a.label);
}

void reset(int tab)
{
    if (tab != 2) {
        input_kbm_reset_device(0);
        for (auto &h : hot) h.key = h.initial;
    }
    if (tab != 1) {
        input_kbm_reset_device(1);
        for (auto &h : hot) h.mouse = 0;
        for (int i = 0; i < KBM_OPTIONS; ++i) input_kbm_steer_set(i, input_kbm_steer_default(i));
        host::mouse_keep_set(true);
    }
    if (!tab) {
        input_bind_reset();
        if (port_twin_available()) port_twin_set(1);
    }
}

// Older layouts routed keys through the controller assignments. Resolve those
// assignments once, so subsequent controller edits leave the keys alone. Save
// the conversion only when the player actually changes a control.
void prepare_layout()
{
    if (logicalLayout || host::g_file.empty()) return;
    logicalLayout = true;
    const auto list = actions();
    for (unsigned i = 0; i < input_kbm_count(); ++i) {
        unsigned raw = input_kbm_get(i), mapped = raw;
        if (!raw) continue;
        unsigned sources = 0;
        for (unsigned t = 1; t < input_kbm_target_count(); ++t)
            if (raw & (1u << t))
                for (unsigned s = 1; s < input_source_count(); ++s)
                    if (!_stricmp(input_source_name(s), input_kbm_target_name(t))) sources |= 1u << s;
        for (const Action &a : list) {
            if (!a.target || a.pad == ~0u) continue;
            if (input_bind_get(a.pad) & sources) mapped |= 1u << a.target;
            else mapped &= ~(1u << a.target);
        }
        if (mapped == raw) continue;
        for (unsigned t = 1; t < input_kbm_target_count(); ++t)
            if ((mapped ^ raw) & (1u << t)) input_kbm_toggle(i, t);
        char buf[256];
        migrated["kbm-" + lower(input_kbm_name(i))] = lower(input_kbm_text(i, buf, sizeof buf));
    }
}

Settings snapshot()
{
    Settings m;
    char buf[256];
    for (unsigned i = 0; i < input_kbm_count(); ++i)
        m["kbm-" + lower(input_kbm_name(i))] = lower(input_kbm_text(i, buf, sizeof buf));
    for (auto &h : hot) m[std::string("hotkey-") + h.id] = std::to_string(h.key) + "," + std::to_string(h.mouse);
    for (int i = 0; i < KBM_OPTIONS; ++i) {
        int v = input_kbm_steer_get(i);
        m[input_kbm_steer_key(i)] = i == KBM_STEER_SENSITIVITY ? std::to_string(v) : v ? "on" : "off";
    }
    m["keep-pointer"] = host::mouse_keep() ? "on" : "off";
    if (port_twin_available()) m["twin-stick"] = port_twin_get() ? "on" : "off";
    unsigned n = 0;
    const PortAction *pad = console_actions(&n);
    for (unsigned i = 0; i < n && i < 32; ++i) m["bind-" + lower(pad[i].name)] = lower(input_bind_text(i, buf, sizeof buf));
    m["bind-fast-forward"] = lower(input_bind_text(INPUT_BIND_SPEED, buf, sizeof buf));
    m["bind-rewind"] = lower(input_bind_text(INPUT_BIND_REWIND, buf, sizeof buf));
    return m;
}

void save_changes(const Settings &before)
{
    Settings changes;
    for (const auto &[k, v] : snapshot()) {
        auto old = before.find(k);
        if (old == before.end() ? v != "none" : v != old->second) changes[k] = v;
    }
    if (changes.empty()) return;
    changes.insert(migrated.begin(), migrated.end());
    changes["controls-layout"] = "logical";
    host::settings_update(changes);
    migrated.clear();
}
} // namespace controls
