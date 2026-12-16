// The Tools menu of a local agent session (--agent-tools on; live_agent_ipc.h): Start, Pause, Resume, Stop, the
// player agents (1..4), the 5th Director agent and "Human input pauses agents", the title bar's pill and the
// Ctrl+Shift+A / Ctrl+Shift+S hotkeys. Without --agent-tools none of it exists.
// Nearest existing: host_menu_extra.cpp - a console's or game's own entries; these are the base's and run a worker.
#pragma once

namespace host {

constexpr unsigned kAgentStart = 4100, kAgentPause = 4101, kAgentResume = 4102, kAgentStop = 4103,
                   kAgentPlayers = 4110, // 4110..4113: 1..4 player agents
                   kAgentDirector = 4114, kAgentHumanPause = 4115, kAgentStatus = 4116;

void agent_menu_append(void *bar_menu);  // host_menu.cpp's build_menu: "&Tools" after App and Settings
void agent_menu_sync();                  // each menu opening: labels, marks and greys follow the session
bool agent_menu_command(unsigned id);    // a Tools entry or the pill: handled
bool agent_hotkey(int scancode, unsigned mods); // controls::event, before the game's keys: handled
void agent_tick();                       // each pump: the worker's job, the pill
int agent_pill(wchar_t *text, unsigned cap); // the bar's pill: 0 hidden, 1 agents playing, 2 paused

} // namespace host
