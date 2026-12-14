// Launch-only adapters save --net and optionally restart from the shared
// Online panel. Live adapters change rooms at their next safe point.
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <fstream>
#include <string>
#include <vector>
#include "game_log.h"
#include "host.h"
#include "host_internal.hpp"
#include "customiser.hpp"

namespace {

std::string g_now = "Now: playing alone", g_lock, g_run = "off", g_saved;
bool g_read;

std::wstring widen(const std::string &s) { return std::wstring(s.begin(), s.end()); } // the texts here are ASCII
std::string narrow(const std::wstring &s)
{
    std::string n;
    for (wchar_t c : s) n += c < 0x80 ? static_cast<char>(c) : '?';
    return n;
}

// The saved choice: the settings file's net line, else what this run is.
const std::string &saved()
{
    if (!g_read && !host::g_file.empty()) {
        std::ifstream in(host::g_file);
        std::string line;
        while (std::getline(in, line)) {
            std::string text = host::trim(line.substr(0, line.find('#')));
            size_t eq = text.find('=');
            if (eq != std::string::npos && host::trim(text.substr(0, eq)) == "net") g_saved = host::trim(text.substr(eq + 1));
        }
    }
    g_read = true;
    return g_saved.empty() ? g_run : g_saved;
}

// The game again, with --net value (and the extra arguments): this one closes once the new one has started. This run's
// own --net... and --online-note choices are left out.
bool restart(HWND hwnd, const std::string &value, const std::string &extra = "")
{
    std::vector<std::wstring> add{L"--net", widen(value)};
    for (size_t at = 0; at < extra.size();) { // the extra arguments, separated by spaces
        size_t end = extra.find(' ', at);
        if (end == std::string::npos) end = extra.size();
        if (end > at) add.push_back(widen(extra.substr(at, end - at)));
        at = end + 1;
    }
    unsigned long pid = host::start_again(hwnd, {L"--net*", L"--online-note"}, add, "online");
    if (pid) game_log_line("online: started process %lu with --net %s %s; this one ends", pid, value.c_str(), extra.c_str());
    return pid != 0;
}

} // namespace

namespace host {
const char *online_now() { return g_now.c_str(); }
const std::string &online_saved() { return saved(); }

bool online_apply(const std::string &value, bool now)
{
    g_saved = value;
    host::settings_set("net", value);
    return !now || restart(static_cast<HWND>(host_window_hwnd()), value);
}

const char *online_locked() { return g_lock.empty() ? nullptr : g_lock.c_str(); }

// This program again on its own command line, less the options in drop (each with its value; "--net*": every option
// starting --net) and the one-start-only --level-play, then add; the new run waits for this one to end (PORT_RESUME_WAIT, host_resume.cpp's way) and this one
// closes. The new process's id, 0 if it could not start (logged).
unsigned long start_again(void *hwnd, const std::vector<std::wstring> &drop, const std::vector<std::wstring> &add, const char *who)
{
    int n = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &n), exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmd = arg_text(exe), next;
    // A launcher may have supplied defaults on the original command line.
    // Let newer menu choices win on a restart, retaining unrelated overrides.
    std::map<std::wstring, std::wstring> saved;
    if (!g_file.empty()) {
        auto args = settings_args(g_file, false);
        for (size_t i = 0; i + 1 < args.size(); i += 2)
            saved[widen(args[i])] = widen(args[i + 1]);
    }
    std::vector<std::wstring> balance;
    bool updated = customiser::restart_balance(balance);
    bool has_next = false; // a test's --input-next A|B|...: the new copy plays --input A (and --input-next B|...)
    for (int i = 1; argv && i + 1 < n; i++)
        if (std::wstring(argv[i]) == L"--input-next") next = argv[i + 1], has_next = true;
    for (int i = 1; argv && i < n; i++) {
        std::wstring a = argv[i];
        bool dropped = std::any_of(drop.begin(), drop.end(), [&a](const std::wstring &d) {
            return !d.empty() && d.back() == L'*' ? a.rfind(d.substr(0, d.size() - 1), 0) == 0 : a == d;
        });
        if (i + 1 < n) {
            if (updated && a == L"--mod") dropped = true;
            if (updated && a == L"--save-dir") {
                auto dir = std::filesystem::path(argv[i + 1]).lexically_normal();
                const auto managed = data_dir() / "experience/saves";
                if (dir == managed || dir.parent_path() == managed) dropped = true;
            }
            if (a == L"--audio-stem") {
                std::wstring stem = argv[i + 1];
                if (saved.count(L"--audio.stem." + stem.substr(0, stem.find(L'=')))) dropped = true;
            }
            if (a == L"--addon") {
                std::wstring name = argv[i + 1];
                const auto key = L"--addon." + name.substr(0, name.find(L'='));
                if (updated && key == L"--addon.lua_mods") dropped = true;
                if (!dropped && saved.count(key)) {
                    cmd += L" --addon " + arg_text(key.substr(8) + L"=" + saved.at(key));
                    ++i;
                    continue;
                }
            }
            if ((a == L"--aspect" || a == L"--internal-res" || a == L"--msaa") && saved.count(a)) dropped = true;
            if (a == L"--mod" && saved.count(L"--addon.lua_mods") && saved.at(L"--addon.lua_mods") == L"off")
                dropped = true;
        }
        if (has_next && (a == L"--input" || a == L"--input-next")) dropped = true;
        if (a == L"--level-play" || a.rfind(L"--level-edit-", 0) == 0 || dropped) {
            i++; // and its value (the editor's tests open it once, in this process only)
            continue;
        }
        cmd += L" " + arg_text(a);
    }
    LocalFree(argv);
    if (has_next) {
        size_t bar = next.find(L'|');
        cmd += L" --input " + arg_text(next.substr(0, bar));
        if (bar != std::wstring::npos) cmd += L" --input-next " + arg_text(next.substr(bar + 1));
    }
    customiser::restart_display(balance);
    for (const auto &a : balance) cmd += L" " + arg_text(a);
    for (const std::wstring &a : add) cmd += L" " + arg_text(a);
    std::wstring pid = std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"PORT_RESUME_WAIT", pid.c_str()); // the child inherits it
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);
    DWORD err = GetLastError();
    SetEnvironmentVariableW(L"PORT_RESUME_WAIT", nullptr);
    if (!ok) {
        game_log_line("%s: could not start the game again (error %lu)", who, err);
        return 0;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    game_log_line("%s: started process %lu: %s", who, pi.dwProcessId, narrow(cmd).c_str());
    if (hwnd) PostMessageW(static_cast<HWND>(hwnd), WM_CLOSE, 0, 0); // none: the console ends this run itself
    return pi.dwProcessId;
}

} // namespace host

// A console whose online play is in the game's own menus (no Online menu): the game again at once with --net value and
// the extra arguments (space-separated), nothing asked; 1 when the new one started (the caller then ends this one).
extern "C" int host_online_restart(const char *value, const char *extra)
{
    return restart(nullptr, value ? value : "off", extra ? extra : "") ? 1 : 0; // the console ends this run (port_exit)
}

// The Online menu's saved choice back to playing alone (a console without the menu has no other way to change it).
extern "C" void host_online_forget(void)
{
    if (saved() == "off") return;
    g_saved = "off";
    host::settings_set("net", "off");
    game_log_line("online: the saved --net choice is back to off (online play is in the game's own menu)");
}

// save_state.c (C): why a match locks the entries that change the game, or NULL
extern "C" const char *host_online_locked(void) { return host::online_locked(); }

extern "C" void host_online_match(int hosting, const char *status)
{
    if (!status) {
        g_now = "Now: playing alone";
        g_run = "off";
        g_lock.clear();
        port_speed_allow(1);
        return;
    }
    g_now = std::string("Now: ") + (status ? status : "");
    g_run = hosting ? "on" : "join";
    g_lock = "locked during online play: it would change the game for both players";
    port_speed_allow(0); /* fast forward and Game speed: never online (speed.c) */
    game_log_line("online: %s; the menu's entries that would change the game are locked until this run ends", g_now.c_str());
}

// host.h: the game again with these options in place of its own ("--level-mod on --level-play on")
extern "C" int port_start_again(const char *args)
{
    std::vector<std::wstring> add, drop;
    std::string s = args ? args : "";
    for (size_t i = 0; i < s.size();) {
        while (i < s.size() && s[i] == ' ') i++;
        size_t j = s.find(' ', i);
        if (j == std::string::npos) j = s.size();
        if (j > i) {
            std::wstring w = widen(s.substr(i, j - i));
            add.push_back(w);
            if (w.rfind(L"--", 0) == 0) drop.push_back(w);
        }
        i = j;
    }
    unsigned long pid = host::start_again(host_window_hwnd(), drop, add, "start again");
    if (pid) game_log_line("start again: process %lu started with %s; this one ends", pid, s.c_str());
    return pid != 0;
}
