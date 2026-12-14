// One editing session. The launcher supplies the balance schema and aliases
// for its version 1 JSON presets. Native switches always come from this build.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace host { enum class SettingsTab; }
namespace customiser {
std::string menu_text(std::string_view text);
struct Addon {
    std::string id, label, detail, section, key;
    bool available, live, checked, save_isolated;
    unsigned index;
    bool previewed = checked;
    bool in_selection() const { return available && !save_isolated; }
};
struct Slider {
    std::string id, label;
    int low, high, step, retail, value;
    bool muted = false, advanced = false;
    int handle = -1;
    int saved_value = -1;
    bool saved_mute = false;
};
struct Model {
    std::vector<Addon> addons;
    std::vector<Slider> balance, stems;
    std::vector<std::string> presets;
    std::string aspect, resolution, msaa, revision, selected, message, body, title;
    bool dirty = false, locked = false, card = false, display = false, has_msaa = false;
    bool pixels = false, can_resume = false;
    int output = -1;
    int command = -1;
    unsigned choice = 0;
    char name[129]{};
    bool isolated() const;
    int available() const;
    int enabled() const;
    void defaults(bool enhanced);
    void toggle(Addon &a);
    void quality(const std::string &key, const std::string &value);
};
extern Model model;
void open();
void preview_addons();
void resume();
bool draw(host::SettingsTab &page);
bool save();
void custom_display(unsigned item, unsigned choice);
void read_profile(Model &m);
bool write_profile(Model &m, const std::string &name);
bool load_preset(const std::string &name);
bool restart_balance(std::vector<std::wstring> &args);
void restart_display(std::vector<std::wstring> &args);
} // namespace customiser
