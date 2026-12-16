// The Tools menu, the pill and the hotkeys of a local agent session (host_agent_menu.hpp), and the worker it runs:
// py -3.12 <--agent-script> in a Job Object that kills it when the game closes or crashes.
// Nearest existing: host_menu_extra.cpp - entries the game thread applies; these drive live_agent_ipc.h directly.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdio>
#include <string>
#include "host_agent_menu.hpp"
#include "host_internal.hpp"
#include "live_agent_ipc.h"
#include "game_log.h"
#include "host.h"

extern "C" int port_pads_max(void); // input.c

namespace {

constexpr int kScancodeS = 22; // SDL_SCANCODE_S
constexpr unsigned kCtrl = 0x0040u | 0x0080u, kShift = 0x0001u | 0x0002u, kAlt = 0x0100u | 0x0200u; // SDL_KMOD_*

HMENU g_tools, g_players;
HANDLE g_job, g_proc;
u32 g_flags_shown = ~0u;
int g_state_shown = -1;

std::wstring wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? static_cast<size_t>(n - 1) : 0u, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    return w;
}

void arg(std::wstring &cmd, const wchar_t *name, const char *value)
{
    if (value && *value) cmd += std::wstring(L" ") + name + L" \"" + wide(value) + L"\"";
}

void reap()
{
    if (g_job) {
        TerminateJobObject(g_job, 0);
        CloseHandle(g_job);
        g_job = nullptr;
    }
    if (g_proc) CloseHandle(g_proc), g_proc = nullptr;
}

// The worker, unless --agent-script is missing: then the pipe waits 20 s for a manual attach.
void spawn()
{
    const char *script = live_agent_setting("script");
    if (!*script) {
        game_log_line("agents: no --agent-script: attach with local_agent_session.py --attach-pid %lu", GetCurrentProcessId());
        return;
    }
    reap();
    g_job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!g_job || !SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &limit, sizeof limit)) {
        live_agent_stop("no job object for the worker");
        return reap();
    }
    u32 flags = live_agent_flags();
    std::wstring cmd = L"py -3.12 -B \"" + wide(script) + L"\" --attach-pid " + std::to_wstring(GetCurrentProcessId());
    arg(cmd, L"--pipe", live_agent_pipe_name());
    arg(cmd, L"--preset", live_agent_setting("preset"));
    arg(cmd, L"--url", live_agent_setting("url"));
    arg(cmd, L"--model-id", live_agent_setting("model"));
    arg(cmd, L"--game", live_agent_setting("game"));
    cmd += L" --players " + std::to_wstring(live_agent_players()) + L" --director " + ((flags & LIVE_F_DIRECTOR) ? L"1" : L"0");
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) {
        game_log_line("agents: cannot start the worker (error %lu)", GetLastError());
        live_agent_stop("the worker did not start");
        return reap();
    }
    if (!AssignProcessToJobObject(g_job, pi.hProcess)) { // never leave a worker the game cannot reap
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
        live_agent_stop("the worker could not join its job");
        return reap();
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    g_proc = pi.hProcess;
    game_log_line("agents: worker %lu started", pi.dwProcessId);
}

void start()
{
    if (live_agent_state() == LIVE_STOPPED && live_agent_start()) spawn();
}

void toggle()
{
    switch (live_agent_state()) {
    case LIVE_STOPPED: start(); break;
    case LIVE_ACTIVE: live_agent_pause(0); break;
    default: live_agent_resume(); break;
    }
}

} // namespace

namespace host {

void agent_menu_append(void *bar_menu)
{
    if (!live_agent_tools()) return;
    g_tools = CreatePopupMenu(), g_players = CreatePopupMenu();
    for (int n = 1; n <= 4; n++)
        AppendMenuW(g_players, MF_STRING, kAgentPlayers + n - 1, n == 1 ? L"&1 Player" : (L"&" + std::to_wstring(n) + L" Players").c_str());
    AppendMenuW(g_tools, MF_STRING, kAgentStart, L"&Start local agent session\tCtrl+Shift+A");
    AppendMenuW(g_tools, MF_STRING, kAgentStop, L"S&top local agent session\tCtrl+Shift+S");
    AppendMenuW(g_tools, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(g_tools, MF_POPUP, reinterpret_cast<UINT_PTR>(g_players), L"&Player agents");
    AppendMenuW(g_tools, MF_STRING, kAgentDirector, L"5th &Director agent");
    AppendMenuW(g_tools, MF_STRING, kAgentHumanPause, L"&Human input pauses agents");
    AppendMenuW(g_tools, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(g_tools, MF_STRING | MF_GRAYED, kAgentStatus, L"Status: stopped");
    AppendMenuW(static_cast<HMENU>(bar_menu), MF_POPUP, reinterpret_cast<UINT_PTR>(g_tools), L"&Tools");
    agent_menu_sync();
}

void agent_menu_sync()
{
    if (!g_tools) return;
    int st = live_agent_state(), players = live_agent_players(), max = port_pads_max();
    u32 flags = live_agent_flags();
    const char *blocked = live_agent_blocked();
    UINT first = st == LIVE_STOPPED ? kAgentStart : st == LIVE_ACTIVE ? kAgentPause : kAgentResume;
    const wchar_t *label = st == LIVE_STOPPED ? L"&Start local agent session\tCtrl+Shift+A"
                         : st == LIVE_ACTIVE ? L"&Pause agents\tCtrl+Shift+A" : L"&Resume agents\tCtrl+Shift+A";
    ModifyMenuW(g_tools, 0, MF_BYPOSITION | MF_STRING | (st == LIVE_STOPPED && blocked ? MF_GRAYED : 0u), first, label);
    EnableMenuItem(g_tools, kAgentStop, MF_BYCOMMAND | (st == LIVE_STOPPED ? MF_GRAYED : MF_ENABLED));
    for (int n = 1; n <= 4; n++)
        EnableMenuItem(g_players, kAgentPlayers + n - 1, MF_BYCOMMAND | (n > max ? MF_GRAYED : MF_ENABLED));
    CheckMenuRadioItem(g_players, kAgentPlayers, kAgentPlayers + 3, kAgentPlayers + players - 1, MF_BYCOMMAND);
    CheckMenuItem(g_tools, kAgentDirector, MF_BYCOMMAND | ((flags & LIVE_F_DIRECTOR) ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(g_tools, kAgentHumanPause, MF_BYCOMMAND | ((flags & LIVE_F_HUMAN_PAUSE) ? MF_CHECKED : MF_UNCHECKED));
    char detail[64] = "";
    live_agent_status(detail, sizeof detail);
    std::wstring status = L"Status: ";
    if (st == LIVE_STOPPED) status += blocked ? wide(blocked) : L"stopped";
    else if (detail[0]) status += wide(detail);
    else status += st == LIVE_PAUSED ? L"paused" : live_agent_attached() ? L"playing" : L"waiting for the worker";
    ModifyMenuW(g_tools, kAgentStatus, MF_BYCOMMAND | MF_STRING | MF_GRAYED, kAgentStatus, status.c_str());
}

bool agent_menu_command(unsigned id)
{
    if (!g_tools || id < kAgentStart || id > kAgentStatus) return false;
    if (id == kAgentStart) start();
    else if (id == kAgentPause) live_agent_pause(0);
    else if (id == kAgentResume) live_agent_resume();
    else if (id == kAgentStop) live_agent_stop("Tools > Stop");
    else if (id >= kAgentPlayers && id < kAgentPlayers + 4) live_agent_set_players(static_cast<int>(id - kAgentPlayers + 1));
    else if (id == kAgentDirector) live_agent_set_director(!(live_agent_flags() & LIVE_F_DIRECTOR));
    else if (id == kAgentHumanPause) live_agent_set_human_pause(!(live_agent_flags() & LIVE_F_HUMAN_PAUSE));
    agent_tick();
    return true;
}

bool agent_hotkey(int scancode, unsigned mods)
{
    if (!live_agent_tools() || !(mods & kCtrl) || !(mods & kShift) || (mods & kAlt)) return false;
    if (scancode == live_agent_hotkey()) {
        game_log_line("shortcut: Ctrl+Shift (agents pause / resume)");
        toggle();
    } else if (scancode == kScancodeS) {
        if (live_agent_state() != LIVE_STOPPED) live_agent_stop("Ctrl+Shift+S");
    } else {
        return false;
    }
    agent_tick();
    return true;
}

void agent_tick()
{
    if (!g_tools) return;
    if (live_agent_take_reap()) reap();
    int st = live_agent_state();
    if (st != LIVE_STOPPED && g_proc && WaitForSingleObject(g_proc, 0) == WAIT_OBJECT_0 && !live_agent_attached())
        live_agent_stop("the worker exited before it attached");
    u32 flags = live_agent_flags();
    if (st == g_state_shown && flags == g_flags_shown) return;
    g_state_shown = st, g_flags_shown = flags;
    bar_redraw();
}

int agent_pill(wchar_t *text, unsigned cap)
{
    if (!g_tools || !cap) return 0;
    int st = live_agent_state();
    u32 flags = live_agent_flags(), players = (flags >> LIVE_F_PLAYERS_SHIFT) & 0xfu;
    if (st == LIVE_STOPPED) return text[0] = 0, 0;
    if (st == LIVE_PAUSED)
        swprintf(text, cap, (flags & LIVE_F_HUMAN_TRIPPED) ? L"❚❚ Paused (Human)" : L"❚❚ Agents Paused");
    else
        swprintf(text, cap, L"● Agents %uP%ls", players, (flags & LIVE_F_DIRECTOR) ? L"+D" : L"");
    return st == LIVE_PAUSED ? 2 : 1;
}

} // namespace host
