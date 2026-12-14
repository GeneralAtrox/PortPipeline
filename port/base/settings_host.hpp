// Host preferences use the same live callbacks and settings keys as shortcuts.
// The launcher's versioned experience profile is managed separately by Model.
#pragma once
#include <algorithm>
#include <string_view>
#include "third_party/imgui/imgui.h"
#include "autoload.h"
#include "level_edit.h"
#include "present.h"
#include "rewind.h"
#include "host.h"
#include "host_internal.hpp"
#include "controls.hpp"
#include "customiser.hpp"

namespace customiser {
namespace {
using host::SettingsTab;

void preference(const char *label, const char *key, bool &value)
{
    if (ImGui::Checkbox(label, &value)) host::settings_set(key, value ? "on" : "off");
}

void switch_setting(const char *label, const char *key, int current, void (*set)(int))
{
    bool value = current != 0;
    preference(label, key, value);
    if (value != (current != 0)) set(value);
}

// Keep the original entry index for tagged commands and dynamic lists. The
// game's event queue consumes them once Settings returns to the game loop.
bool extras(SettingsTab page)
{
    unsigned count;
    const auto *items = host::menu_extras(&count);
    bool first = true;
    for (unsigned i = 0; i < count; ++i) {
        const auto &e = items[i];
        std::string_view menu = e.menu;
        if (menu == "File" || menu == "Author's Selection") continue;
        auto tab = menu == "Display" || menu == "Video" ? SettingsTab::Rendering :
                   menu == "Input" ? SettingsTab::Inputs : SettingsTab::Game;
        if (tab != page) continue;
        std::string_view key = e.setting ? e.setting : "";
        if (key == "aspect" || key == "msaa" || key == "internal-res") continue;
        if (first) {
            controls::section_text(page == SettingsTab::Game ? "Game options" : "Additional options");
            first = false;
        }
        auto label = menu_text(e.label);
        ImGui::PushID(static_cast<int>(i));
        ImGui::BeginDisabled(e.available && !e.available());
        int pick = -1;
        if (e.kind == PORT_MENU_COMMAND) {
            if (ImGui::Button(label.c_str())) pick = 0;
        } else if (e.kind == PORT_MENU_CHECK) {
            bool checked = e.get() != 0;
            if (ImGui::Checkbox(label.c_str(), &checked)) pick = 0;
        } else {
            int current = e.kind == PORT_MENU_CHOICE ? e.get() : -1;
            auto value = current >= 0 && static_cast<unsigned>(current) < e.n_choices ? menu_text(e.choices[current]) : "Choose...";
            ImGui::TextWrapped("%s", label.c_str());
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##value", value.c_str(), ImGuiComboFlags_HeightLarge)) {
                std::vector<std::string> list;
                if (e.kind == PORT_MENU_SUBMENU) host::menu_entries(e, &list);
                else for (unsigned j = 0; j < e.n_choices; ++j) list.emplace_back(e.choices[j]);
                if (list.empty()) ImGui::TextDisabled("No entries yet");
                for (int j = 0; j < static_cast<int>(list.size()); ++j) {
                    ImGui::PushID(j);
                    if (ImGui::Selectable(menu_text(list[j]).c_str(), j == current)) pick = j;
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
        }
        ImGui::EndDisabled();
        ImGui::PopID();
        if (pick < 0) continue;
        if (e.kind == PORT_MENU_COMMAND || e.kind == PORT_MENU_SUBMENU) {
            // Dispatch only after save succeeds and Settings releases its ImGui context.
            model.command = static_cast<int>(i);
            model.choice = static_cast<unsigned>(pick);
            return true;
        }
        host::menu_extra_apply(i, static_cast<unsigned>(pick));
    }
    return false;
}

bool gameplay()
{
    controls::section_text("Gameplay");
    static const char *labels[] = {"Off", "15 s", "30 s", "1 min", "2 min", "5 min"};
    static constexpr unsigned seconds[] = {0, 15, 30, 60, 120, 300};
    unsigned current = rewind_seconds();
    bool supported = rewind_supported() != 0;
    int pick = static_cast<int>(std::find(std::begin(seconds), std::end(seconds), current) - seconds);
    ImGui::BeginDisabled(model.locked || (!current && !supported));
    ImGui::SetNextItemWidth(112);
    if (ImGui::Combo("Gameplay Rewind", &pick, labels, IM_ARRAYSIZE(labels))) rewind_set_seconds(seconds[pick]);
    ImGui::EndDisabled();
    auto usage = rewind_usage();
    auto mb = [](u64 n) { return static_cast<unsigned>((n + 1048575) >> 20); };
    if (!supported) ImGui::TextDisabled("Gameplay rewind is unavailable for this game.");
    else {
        if (usage.estimated_gpu)
            ImGui::TextWrapped("~%u MB RAM  /  ~%u MB VRAM  /  0 MB disk", mb(usage.estimated_ram), mb(usage.estimated_gpu));
        else ImGui::TextWrapped("%s%u MB RAM  /  0 MB disk", usage.estimated_ram ? "~" : "", mb(usage.estimated_ram));
        if (usage.ram || usage.gpu)
            ImGui::TextDisabled("Using %u MB RAM + %u MB VRAM  /  %u checkpoints", mb(usage.ram), mb(usage.gpu), usage.points);
        else if (usage.points) ImGui::TextDisabled("%u checkpoints", usage.points);
    }
    ImGui::BeginDisabled(host::online_locked() != nullptr);
    preference("Pause when unfocused", "pause-unfocused", host::prefs().pause_unfocused);
    if (autoload_available()) switch_setting("Auto-load save on startup", "auto-load", autoload_get(), autoload_set);
    bool close = false;
    if (level_edit_provider() && ImGui::Button("Level editor...") && save()) {
        level_edit_request();
        close = true;
    }
    if (model.can_resume && ImGui::Button("Resume before the last crash...") && save()) host::resume_start(host_window_hwnd());
    ImGui::EndDisabled();
    return close;
}

void audio_preferences()
{
    int volume = audio_volume();
    ImGui::TextUnformatted("Output volume");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderInt("##volume", &volume, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp)) {
        audio_set_volume(volume, 0);
        host::settings_set("volume", std::to_string(audio_volume()));
    }
    preference("Mute when unfocused", "mute-unfocused", host::prefs().mute_unfocused);
}

void pacing()
{
    controls::section_text("Frame pacing");
    bool cap = (port_console.flags & PORT_CONSOLE_FPSCAP) != 0;
    unsigned fps = extra_fps();
    std::string preview = fps ? std::to_string(fps) + " FPS" : "Uncapped";
    ImGui::TextUnformatted("FPS cap");
    ImGui::SetNextItemWidth(-1);
    ImGui::BeginDisabled(!cap);
    if (ImGui::BeginCombo("##cap", cap ? preview.c_str() : "Console timing")) {
        for (unsigned n : {0u, 60u, 120u, 144u, 240u}) {
            auto name = n ? std::to_string(n) + " FPS" : "Uncapped";
            if (ImGui::Selectable(name.c_str(), fps == n)) {
                extra_set_fps(n);
                host::settings_set("fps", std::to_string(extra_fps()));
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    int vsync = gfx_vsync() != 0;
    ImGui::TextUnformatted("Present mode / VSync");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::Combo("##present", &vsync, "Immediate\0VSync\0")) {
        gfx_set_vsync(vsync);
        host::settings_set("vsync", gfx_vsync() ? "on" : "off");
    }
    preference("FPS counter", "fps-counter", host::prefs().fps_counter);
}

bool inputs()
{
    switch_setting("Rumble", "rumble", input_rumble(), input_set_rumble);
    ImGui::SameLine();
    switch_setting("Controller pictures", "pad-art", pad_art_on(), pad_art_set);
    bool close = extras(SettingsTab::Inputs);
    controls::draw();
    return close;
}
} // namespace
} // namespace customiser
