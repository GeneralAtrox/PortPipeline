// Apply edits through the same kit callbacks and settings file as the menu.
// Mixers cache gains at startup, so edits to stems never race a device callback.
#include <algorithm>
#include <fstream>
#include <map>
#include <windows.h>
#include "audio_stems.h"
#include "customiser.hpp"
#include "host.h"
#include "host_internal.hpp"
#include "port_addon.h"
#include "present.h"
extern "C" int session_replaying(void);

namespace customiser {
Model model;

// Decode Win32 mnemonics for display only. A doubled '&' represents one
// literal ampersand. Leave the menu tables and stored values untouched.
std::string menu_text(std::string_view text)
{
    std::string result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '&') {
            if (i + 1 == text.size()) break;
            ++i;
        }
        result += text[i];
    }
    return result;
}

namespace {
using Settings = std::map<std::string, std::string>;
std::vector<std::wstring> pending_display;
Settings saved()
{
    Settings out;
    std::ifstream in(host::g_file);
    for (std::string s; std::getline(in, s);) {
        s = s.substr(0, s.find('#'));
        auto eq = s.find('=');
        if (eq != s.npos) out[host::trim(s.substr(0, eq))] = host::trim(s.substr(eq + 1));
    }
    return out;
}

std::string selector(const Addon &a)
{
    if (a.save_isolated) return {};
    const auto &id = a.id;
    if (id.ends_with("_widescreen") || id.ends_with("_aspect")) return "aspect";
    if (id.ends_with("_hires_efb") || id.ends_with("_resolution")) return "internal-res";
    if (id.ends_with("_msaa")) return "msaa";
    return {};
}

bool pick(const std::string &key, const std::string &value)
{
    unsigned count;
    const auto *extra = host::menu_extras(&count);
    for (unsigned i = 0; i < count; ++i) {
        const auto &e = extra[i];
        if (!e.setting || key != e.setting || !e.choices || e.tag || !e.set || (e.available && !e.available())) continue;
        for (unsigned j = 0; j < e.n_choices; ++j)
            if (value == (e.values ? e.values[j] : e.choices[j])) {
                e.set(static_cast<int>(j));
                return true;
            }
    }
    return false;
}
} // namespace

// Console-provided Custom... dialogs validate and save their own value.
// Re-read it after the dialog so a later edit cannot save the old choice.
void custom_display(unsigned item, unsigned choice)
{
    unsigned count;
    auto *entries = host::menu_extras(&count);
    if (item >= count || !entries[item].setting || !save()) return;
    const std::string key = entries[item].setting;
    auto before = saved();
    host::menu_extra_apply(item, choice);
    auto after = saved();
    if (after.contains(key) && after[key] != before[key]) {
        model.quality(key, after[key]);
        model.selected.clear();
    }
}

int Model::available() const
{
    return static_cast<int>(std::count_if(addons.begin(), addons.end(), [](const auto &a) { return a.in_selection(); }));
}
int Model::enabled() const
{
    return static_cast<int>(std::count_if(addons.begin(), addons.end(), [](const auto &a) {
        return a.in_selection() && a.checked;
    }));
}
bool Model::isolated() const
{
    return std::any_of(balance.begin(), balance.end(), [](const auto &s) { return s.value != s.retail; });
}

void Model::defaults(bool enhanced)
{
    for (auto &a : addons) a.checked = enhanced && a.in_selection();
    for (auto &s : balance) s.value = s.retail;
    for (auto &s : stems) s.value = s.retail, s.muted = false;
    aspect = enhanced ? (display ? "auto" : "fit") : "4:3";
    resolution = enhanced ? "auto" : "1x";
    msaa = enhanced && has_msaa ? "4x" : "1x";
    selected.clear();
    dirty = true;
}

void Model::toggle(Addon &a)
{
    a.checked = !a.checked;
    auto key = selector(a);
    if (key == "aspect") aspect = a.checked ? (display ? "auto" : "fit") : "4:3";
    if (key == "internal-res") resolution = a.checked ? "auto" : "1x";
    if (key == "msaa") msaa = a.checked ? "4x" : "1x";
    dirty = true;
}

void preview_addons()
{
    if (model.locked || !model.dirty) return;
    for (auto &a : model.addons) {
        if (!a.live || !a.available || a.checked == a.previewed) continue;
        a.previewed = port_addon_preview(a.index, a.checked) != 0;
        if (a.previewed != a.checked) {
            a.checked = a.previewed;
            model.message = "Could not change " + a.label + ".";
        }
    }
}

static void commit_addons(bool live_only)
{
    unsigned count;
    const auto *items = port_addons_menu(&count);
    for (const auto &a : model.addons) {
        if (live_only && !a.live) continue;
        const auto &e = items[a.index];
        if ((e.get() != 0) != a.checked && (!a.checked || e.available())) e.set(a.checked);
    }
}

void resume()
{
    // Solo also returns to the game loop. Record live changes before the
    // next pad read without saving the rest of the edit session early.
    if (!model.locked && model.dirty) commit_addons(true);
    if (model.command >= 0) {
        unsigned item = static_cast<unsigned>(model.command);
        model.command = -1;
        host::menu_extra_apply(item, model.choice);
    }
}

void Model::quality(const std::string &key, const std::string &value)
{
    if (key == "aspect") aspect = value;
    if (key == "internal-res") resolution = value;
    if (key == "msaa") msaa = value;
    for (auto &a : addons)
        if (selector(a) == key && a.available) a.checked = value != "4:3" && value != "1x";
    dirty = true;
}

void open()
{
    audio_stem_solo(-1);
    model = {};
    auto &m = model;
    m.locked = host::online_locked() || session_replaying() || host::g_file.empty();
    std::filesystem::path recording;
    unsigned last_frame;
    m.can_resume = !host::online_locked() && host::resume_find(&recording, &last_frame);
    m.output = host::resolution_index();
    m.aspect = gfx_aspect_text();
    m.resolution = "auto";
    m.msaa = "1x";
    auto values = saved();
    unsigned count;
    auto *items = host::menu_extras(&count);
    for (unsigned i = 0; i < count; ++i) {
        auto &e = items[i];
        if (!e.setting) continue;
        if (std::string_view(e.setting) == "internal-res") m.display = true;
        if (std::string_view(e.setting) == "msaa") m.has_msaa = true;
    }
    const auto *addons = port_addons_menu(&count);
    for (unsigned i = 0; i < count; ++i) {
        const auto &e = addons[i];
        const auto &a = *port_addon_info(i);
        // Script VMs are managed by Balance with an isolated save, never enabled by a native preset.
        if (a.flags & PORT_ADDON_MOD_VM) continue;
        m.addons.push_back({a.name, menu_text(a.label), a.description ? a.description : "", "addons", a.name,
                            e.available() != 0, (a.flags & PORT_ADDON_LIVE) != 0, e.get() != 0,
                            (a.flags & PORT_ADDON_SAVE_ISOLATED) != 0, i});
        if (selector(m.addons.back()) == "msaa" && m.addons.back().checked) m.msaa = "4x";
    }
    for (int i = 0;; ++i) {
        const char *label;
        int gain, muted, group;
        const char *id = audio_stem_info(i, &label, &gain, &muted, &group);
        if (!id) break;
        if (group != AUDIO_DEBUG)
            m.stems.push_back({id, label, 0, 200, 1, 100, gain, muted != 0, group == AUDIO_ADVANCED, i});
    }
    std::stable_partition(m.stems.begin(), m.stems.end(), [](const Slider &s) { return !s.advanced; });
    read_profile(m);
    if (values.count("aspect")) m.aspect = values["aspect"];
    if (values.count("internal-res")) m.resolution = values["internal-res"];
    if (values.count("msaa")) m.msaa = values["msaa"];
    for (auto &s : m.stems) {
        auto &v = values["audio.stem." + s.id];
        if (v == "mute") s.muted = true;
        else if (!v.empty()) {
            char *end;
            auto gain = std::strtod(v.c_str(), &end);
            if (!*end && gain >= 0 && gain <= 2) s.value = static_cast<int>(gain * 100 + 0.5), s.muted = false;
        }
        s.saved_value = s.value;
        s.saved_mute = s.muted;
    }
    if (m.locked && m.message.empty()) m.message = "Settings are read-only during this session.";
}

// Some kits take quality switches only at startup. Match the launcher's
// argument units when App > Restart reuses the original command line.
void restart_display(std::vector<std::wstring> &args)
{
    args.insert(args.end(), pending_display.begin(), pending_display.end());
}

bool save()
{
    auto &m = model;
    if (m.locked || !m.dirty) return true;
    preview_addons();
    if (!write_profile(m, "")) return false;
    Settings changes;
    pending_display.clear();
    if (m.display) {
        if (m.pixels) {
            unsigned scale = m.resolution == "auto" ? 0 : static_cast<unsigned>(m.resolution[0] - '0');
            DEVMODEW desk{};
            desk.dmSize = sizeof desk;
            if (scale || EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &desk)) {
                auto w = scale ? port_console.native_w * scale : desk.dmPelsWidth;
                auto h = scale ? port_console.native_h * scale : desk.dmPelsHeight;
                pending_display = {L"--internal-resolution", std::to_wstring(w) + L"x" + std::to_wstring(h)};
            }
        } else if (pick("internal-res", m.resolution)) changes["internal-res"] = m.resolution;
        else pending_display = {L"--internal-res", std::wstring(m.resolution.begin(), m.resolution.end())};
        if (m.has_msaa) {
            if (pick("msaa", m.msaa)) changes["msaa"] = m.msaa;
            else {
                std::wstring samples(m.msaa.begin(), m.msaa.end());
                if (m.pixels && samples.ends_with(L"x")) samples.pop_back();
                pending_display.insert(pending_display.end(), {L"--msaa", samples});
            }
        }
    }
    if (pick("aspect", m.aspect)) changes["aspect"] = m.aspect;
    else {
        const char *aspect = m.aspect == "auto" ? "fit" : m.aspect.c_str();
        if (gfx_set_aspect(aspect)) changes["aspect"] = aspect;
    }
    unsigned count;
    const auto *items = port_addons_menu(&count);
    for (const auto &a : m.addons) changes[items[a.index].setting] = a.checked ? "on" : "off";
    // Only --mod may start the isolated VM. Never save an unconditional "on".
    if (!m.balance.empty() && !m.isolated()) changes["addon.lua_mods"] = "off";
    for (const auto &s : m.stems) {
        // An unrelated edit must not round a saved fractional gain to a whole percent.
        if (s.value == s.saved_value && s.muted == s.saved_mute) continue;
        auto gain = std::to_string(s.value / 100) + "." + std::to_string(100 + s.value % 100).substr(1);
        changes["audio.stem." + s.id] = s.muted ? "mute" : gain;
    }
    if (!host::settings_update(std::move(changes), m.isolated() ? "addon.lua_mods" : "")) {
        m.message = "Could not save settings. Check the game folder.";
        return false;
    }
    commit_addons(false);
    if (m.output >= 0 && m.output != host::resolution_index()) host::resolution_pick(static_cast<unsigned>(m.output));
    for (auto &s : m.stems) {
        s.saved_value = s.value;
        s.saved_mute = s.muted;
    }
    m.dirty = false;
    return true;
}
} // namespace customiser
