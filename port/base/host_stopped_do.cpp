// The stopped screen's words and its four actions (host_stopped_screen.cpp draws them): what each kind of end says to the
// player, Copy agent prompt (a bundle with the reason, the log and the crash's files, scene_bundle.h), Open the log, and Try again (this
// program again on the stopped run's own command line, which waits for that run to end, as File > Restart does).
// Nearest existing: host_online.cpp's start_again - it restarts the run it is in; this process is not that run.
#include <cstdio>
#include <cstring>
#include <string>
#include <windows.h>
#include <shellapi.h>
#include "host.h"
#include "host_internal.hpp"
extern "C" {
#include "scene_json.h"
#include "scene_host.h"
#include "scene_bundle.h"
}
#include <filesystem>
#include <cstdlib>

namespace {

struct Words {
    const char *kind;
    const wchar_t *says;
    bool retry; // Try again may help (the focus starts on it), or not (it starts on Close)
};

const Words k_words[] = {
    {"notready", L"This game isn't ready to play yet: part of its start-up code hasn't been built.", false},
    {"ended", L"The game stopped by itself, before you chose to quit.", true},
    {"unbuilt", L"The game reached a part that hasn't been built yet, so it stopped.", true},
    {"halted", L"The game ran into a problem it couldn't get past, so it stopped.", true},
    {"crash", L"The game crashed. A crash report was saved for the developers.", true},
    {"disc", L"The game's disc image is missing or can't be read.", false},
    {"othergame", L"The disc image is for a different game or region.", false},
    {"device", L"The graphics card stopped responding, so the game had to stop.", true},
    {"memory", L"The game ran out of memory, so it stopped.", true},
    {"watchdog", L"The game stopped responding, so it was stopped.", true},
    {"netdesync", L"The online match went out of step between the two players, so it stopped.", true},
    {"netfailed", L"Online play couldn't start.", true},
    {"failed", L"The game stopped because of an error.", true},
};

std::wstring g_kind, g_tech, g_log, g_title;
unsigned long g_parent;

const Words &words()
{
    for (const Words &w : k_words)
        if (g_kind == std::wstring(w.kind, w.kind + std::strlen(w.kind))) return w;
    return k_words[sizeof k_words / sizeof k_words[0] - 1];
}

bool is_ours(const std::wstring &a)
{
    return a == L"--stopped-screen" || a == L"--stopped-tech" || a == L"--stopped-log" || a == L"--stopped-parent" ||
           a == L"--stopped-window";
}

std::string utf8(const std::wstring &s)
{
    char buf[4096];
    port_utf8(s.c_str(), buf, sizeof buf);
    return buf;
}

} // namespace

namespace host {

void stopped_args(const std::wstring &kind, const std::wstring &tech, const std::wstring &log, unsigned long parent)
{
    g_kind = kind, g_tech = tech, g_log = log, g_parent = parent;
}

void stopped_set_title(const std::wstring &title)
{
    g_title = title;
}

const wchar_t *stopped_says() { return words().says; }
const wchar_t *stopped_tech() { return g_tech.c_str(); }
bool stopped_retry_first() { return words().retry; }

// The stop as a bundle to send, <data>\scene_dumps\crash-<stamp>.zip: the crash's dump, recording and stop file, the run's
// log (and the one before it, for a run that hardly began), the settings and the prompt.
bool stopped_copy(void *)
{
    if (host_headless()) return false;
    Json j{}, p{};
    std::string log = utf8(g_log), kind = utf8(g_kind);
    json_put(&j, "{\"format\":\"dcport_scene_dump_v1\",\"schema_rev\":" SCENE_DUMP_SCHEMA_REV_TEXT ",\"task\":");
    json_str(&j, utf8(g_title).c_str(), 256);
    json_put(&j, ",\"problem\":");
    json_str(&j, utf8(g_tech).c_str(), 512);
    json_put(&j, ",\"capture\":{\"log\":");
    json_str(&j, log.c_str(), 1024);
    json_put(&j, "}");
    scene_last_crash(&j, log.c_str(), kind.c_str());
    json_put(&j, "}");
    json_put(&p, "Investigate this stopped game using the log and crash recording.\n\n");
    json_put(&p, utf8(g_title).c_str());
    json_put(&p, "\nStopped (");
    json_put(&p, kind.c_str());
    json_put(&p, "): ");
    json_put(&p, utf8(g_tech).substr(0, 600).c_str());
    json_put(&p, "\n\nInspect it: py -3.12 port/tools/scene_bundle.py inspect <bundle>\nInside: prompt.txt, capture.json, logs/port.log, "
                 "crash/ (crash.dmp, crash.ptrec: replays to the crash), config/.\n");
    char dir[640], stamp[32], file[3][520];
    std::snprintf(dir, sizeof dir, "%s\\scene_dumps", host_data_folder());
    u32 vb = scene_crash_files(log.c_str(), file);
    scene_stamp(stamp, sizeof stamp);
    SceneBundle *b = j.p && p.p && scene_make_dir(dir) ? bundle_begin(BUNDLE_CRASH, dir, stamp, vb, 0) : nullptr;
    bool ok = false;
    if (b) {
        std::string full = std::string(p.p) + "\ncapture.json:\n" + j.p;
        bundle_mem(b, "prompt.txt", _strdup(full.c_str()), full.size(), 1);
        bundle_mem(b, "capture.json", _strdup(j.p), j.n, 1);
        bundle_common(b, log.c_str(), 0);
        std::error_code ec;
        std::filesystem::path run(g_log), before = run.parent_path() / L"port.1.log";
        if (std::filesystem::file_size(run, ec) < 65536 && !ec && std::filesystem::exists(before, ec))
            bundle_log(b, "logs/prev_port.log", utf8(before.wstring()).c_str(), 0);
        if (file[0][0]) bundle_file(b, "crash/crash.ptrec", file[0], SCENE_INPUT_MAX);
        if (file[1][0]) bundle_file(b, "crash/crash.dmp", file[1], SCENE_CRASH_MAX);
        if (file[2][0]) bundle_file(b, "crash/port.log.stop", file[2], 1u << 16);
        bundle_cap(b, CAP_INPUT, file[0][0] ? "captured" : "not_applicable");
        bundle_cap(b, CAP_DUMP, file[1][0] ? "captured" : "not_applicable");
        ok = bundle_finish(b, p.p, 0) != 0;
    } else if (j.p && p.p) { // nowhere to write it: the words alone
        json_put(&p, j.p);
        ok = scene_clipboard(p.p) != 0;
    }
    free(j.p);
    free(p.p);
    return ok;
}

bool stopped_open_log(void *hwnd)
{
    if (g_log.empty()) return false;
    return reinterpret_cast<INT_PTR>(ShellExecuteW(static_cast<HWND>(hwnd), L"open", g_log.c_str(), nullptr, nullptr,
                                                   SW_SHOWNORMAL)) > 32;
}

// The game again: this command line less the screen's own options (with their values) and a scripted --menu-pick.
bool stopped_try_again()
{
    int n = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &n), exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmd = arg_text(exe);
    for (int i = 1; argv && i < n; i++) {
        std::wstring a = argv[i];
        if (is_ours(a) || a == L"--menu-pick") {
            i++;
            continue;
        }
        cmd += L" " + arg_text(a);
    }
    LocalFree(argv);
    SetEnvironmentVariableW(L"PORT_RESUME_WAIT", std::to_wstring(g_parent).c_str()); // the new run waits for the old
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);
    SetEnvironmentVariableW(L"PORT_RESUME_WAIT", nullptr);
    if (!ok) return false;
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

} // namespace host
