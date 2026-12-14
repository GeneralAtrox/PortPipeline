// Shared model for the Controls window and SDL event dispatch.
#pragma once
#include <map>
#include <string>
#include <vector>
union SDL_Event;

namespace controls {
enum Command { Speed, Rewind, Scrub, Save, Load, Screenshot, Copy, Menu, MenuAlt, Fullscreen, FullAlt, Count };
struct Action {
    std::string label;
    unsigned target = 0; // input_kbm target, or zero for a port shortcut
    unsigned pad = ~0u;  // input_bind index, if the game exposes an assignment
    Command cmd = Count;
};
using Settings = std::map<std::string, std::string>;
std::vector<Action> actions();
std::string source_name(int code);
bool uses_mouse(const Action &a, int code);
std::string binding(const Action &a, bool mouse);
std::string shortcut(Command cmd);
std::string assign(const Action &a, int code); // replace the keys for an action, or move one mouse source
void clear(const Action &a);
void reset(int tab);
void prepare_layout();
Settings snapshot();
void save_changes(const Settings &before);

int option(const char *arg, const char *value);
int key_code(const SDL_Event &e);
bool event(const SDL_Event &e);
bool wheel(int notches);
void release();
void tick();
void init_ui(float scale);
void title_text(const char *text);
void section_text(const char *text);
void set_device(const char *name);
bool capture(const SDL_Event &e);
void draw();
} // namespace controls
