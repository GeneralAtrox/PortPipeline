// One Settings window and one edit session across all three pages.
#include <algorithm>
#include "third_party/imgui/imgui.h"
#include "controls.hpp"
#include "audio_stems.h"
#include "customiser.hpp"
#include "host.h"
#include "host_internal.hpp"
#include "settings_host.hpp"
#include "settings_ui.hpp"

namespace customiser {
namespace {
using namespace settings_ui;

void mark()
{
    model.dirty = true;
    model.message.clear();
    model.selected.clear();
}

void presets()
{
    ImGui::SetNextItemWidth(em(11));
    if (ImGui::BeginCombo("##Preset", model.selected.empty() ? "Presets" : model.selected.c_str())) {
        if (ImGui::Selectable("Author's Selection")) model.defaults(true);
        if (ImGui::Selectable("Original")) model.defaults(false);
        for (const auto &name : model.presets) {
            if (ImGui::Selectable(name.c_str(), name == model.selected)) {
                load_preset(name);
                break;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("Save preset...")) {
        model.name[0] = 0;
        model.message.clear();
        ImGui::OpenPopup("Save preset");
    }
    if (ImGui::BeginPopupModal("Save preset", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(em(20));
        bool enter = ImGui::InputTextWithHint("##Name", "Preset name", model.name, sizeof model.name,
                                              ImGuiInputTextFlags_EnterReturnsTrue);
        if (!model.message.empty()) ImGui::TextColored(muted, "%s", model.message.c_str());
        if ((ImGui::Button("Save") || enter) && *model.name && write_profile(model, model.name)) {
            model.message = "Preset saved";
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void master()
{
    int count = model.enabled();
    int total = model.available();
    bool on = count != 0;
    float h = em(3.9f);
    auto p = ImGui::GetCursorScreenPos();
    float w = room();
    card(h, on);
    ImGui::SetCursorScreenPos({p.x + em(.9f), p.y + em(.45f)});
    ImGui::BeginDisabled(!total);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4{0.18f, 0.23f, 0.30f, 1});
    if (ImGui::Checkbox("Author's Selection", &on)) {
        mark();
        model.defaults(on);
    }
    ImGui::SetItemDefaultFocus();
    ImGui::PopStyleColor();
    ImGui::EndDisabled();
    if (w > em(23)) {
        std::string label = !count ? "Original" : std::to_string(count) + " of " + std::to_string(total) + " enabled";
        ImGui::SameLine(w - ImGui::CalcTextSize(label.c_str()).x - em(1));
        ImGui::TextColored(on ? accent : muted, "%s", label.c_str());
    }
    ImGui::SetCursorScreenPos({p.x + em(.95f), p.y + em(2.35f)});
    ImGui::TextColored(muted, "%s", w < em(32) ? "Toggle all native improvements." :
        "Turn on curated improvements or turn off to restore original settings.");
    ImGui::SetCursorScreenPos({p.x, p.y + h});
    ImGui::Dummy({0, em(.25f)});
}

void addon_section(const char *title, bool save_isolated)
{
    bool first = true;
    for (auto &a : model.addons) {
        if (a.save_isolated != save_isolated) continue;
        if (first) {
            ImGui::PushTextWrapPos();
            controls::section_text(title);
            ImGui::PopTextWrapPos();
            first = false;
        }
        ImGui::PushID(a.id.c_str());
        bool value = a.checked;
        ImGui::BeginDisabled(!a.available);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4{0.145f, 0.18f, 0.23f, 1});
        if (ImGui::Checkbox(a.label.c_str(), &value)) {
            mark();
            model.toggle(a);
        }
        ImGui::PopStyleColor();
        ImGui::EndDisabled();
        ImGui::Indent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::PushStyleColor(ImGuiCol_Text, muted);
        if (!a.available) ImGui::TextWrapped("Unavailable. %s", a.detail.c_str());
        else if (!a.live) ImGui::TextWrapped("%s Applies after restart.", a.detail.c_str());
        else if (!a.detail.empty()) ImGui::TextWrapped("%s", a.detail.c_str());
        ImGui::PopStyleColor();
        ImGui::Unindent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::Separator();
        ImGui::PopID();
    }
}

void addons()
{
    addon_section("Native improvements", false);
    addon_section("Gameplay & character mods (separate save)", true);
}

void combo(const char *label, const char *key, const std::string &current, std::initializer_list<const char *> entries)
{
    auto text = [](const std::string &s) {
        return s == "auto" ? "Automatic" : s == "fit" ? "Fit window" : menu_text(s);
    };
    ImGui::TextUnformatted(label);
    ImGui::SetNextItemWidth(-1);
    ImGui::PushID(key);
    if (ImGui::BeginCombo("##choice", text(current).c_str())) {
        auto option = [&](const std::string &value) {
            if (ImGui::Selectable(text(value).c_str(), current == value)) {
                mark();
                model.quality(key, value);
            }
        };
        for (auto value : entries) option(value);
        // Include extra aspect ratios, exact pixel sizes and custom dialogs
        // the console offers beyond the launcher's standard preset values.
        unsigned count;
        auto *items = host::menu_extras(&count);
        for (unsigned i = 0; i < count; ++i) {
            const auto &e = items[i];
            if (!e.setting || e.setting != std::string_view(key) || !e.choices || e.tag ||
                (e.available && !e.available())) continue;
            for (unsigned j = 0; j < e.n_choices; ++j) {
                std::string value = e.values ? e.values[j] : e.choices[j];
                if (std::find(entries.begin(), entries.end(), value) != entries.end()) continue;
                if (menu_text(value) == "Custom...") {
                    if (ImGui::Selectable("Custom...")) custom_display(i, j);
                } else if (!model.pixels) option(value);
            }
            break;
        }
        ImGui::EndCombo();
    }
    ImGui::PopID();
}

void display()
{
    controls::section_text("Display");
    int full = host::window_fullscreen();
    ImGui::TextUnformatted("Window mode");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::Combo("##mode", &full, "Windowed\0Fullscreen\0")) {
        host::window_set_fullscreen(full != 0);
        model.output = host::resolution_index();
    }
    ImGui::BeginDisabled(model.locked);
    if (model.display)
        combo("Aspect ratio", "aspect", model.aspect, {"auto", "4:3", "16:9", "16:10", "21:9", "fit"});
    else combo("Aspect ratio", "aspect", model.aspect, {"fit", "4:3", "16:9", "16:10", "21:9"});
    ImGui::BeginDisabled(!model.display);
    combo("Internal resolution", "internal-res", model.display ? model.resolution : "Native", {"auto", "1x", "2x", "3x", "4x"});
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!model.has_msaa);
    combo("Anti-aliasing (MSAA)", "msaa", model.has_msaa ? model.msaa : "Unavailable", {"1x", "2x", "4x"});
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::TextUnformatted("Output resolution");
    auto label = host::resolution_label(static_cast<unsigned>(model.output));
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##output", label ? label : "Custom")) {
        for (int i = 0; auto name = host::resolution_label(static_cast<unsigned>(i)); ++i)
            if (ImGui::Selectable(name, model.output == i)) {
                host::resolution_pick(static_cast<unsigned>(i));
                model.output = host::resolution_index();
            }
        ImGui::EndCombo();
    }
    ImGui::Spacing();
}

void sliders(std::vector<Slider> &rows, bool audio)
{
    controls::section_text(audio ? "Audio mixer" : "Game balance");
    if (audio) audio_preferences();
    ImGui::BeginDisabled(model.locked);
    ImGui::TextDisabled("%s", audio ? "100% is the original mix." : "Changes use a separate save profile.");
    if (audio && !rows.empty()) {
        ImGui::TextWrapped("%s", host::manual_pause() ? "Resume the game to use Solo." :
            audio_stem_preview() >= 0 && !audio_stem_preview_ready() ? "Game running. Waiting for a live bus." :
            "Solo runs the game with controls blocked.");
    }
    bool advanced = false;
    for (auto &s : rows) {
        if (s.advanced && !advanced) {
            advanced = true;
            if (!ImGui::CollapsingHeader("Advanced channels")) {
                int selected = audio_stem_preview();
                if (std::any_of(rows.begin(), rows.end(), [selected](const Slider &row) {
                    return row.advanced && row.handle == selected;
                })) audio_stem_solo(-1);
                break;
            }
        }
        ImGui::PushID(s.id.c_str());
        const char *name = audio && s.id == "sfx" ? "SFX" : s.label.c_str();
        bool inline_buttons = room() > ImGui::CalcTextSize(name).x + em(11);
        ImGui::AlignTextToFramePadding();
        ImGui::TextWrapped("%s", name);
        if (audio) {
            if (inline_buttons) ImGui::SameLine();
            if (ImGui::Checkbox("Mute", &s.muted)) mark();
            ImGui::SameLine();
            bool solo = audio_stem_preview() == s.handle;
            ImGui::BeginDisabled(host::manual_pause());
            if (solo) ImGui::PushStyleColor(ImGuiCol_Button, teal);
            if (ImGui::Button(solo ? "Stop###solo" : "Solo###solo", {em(4), 0}))
                audio_stem_solo(solo ? -1 : s.handle);
            if (solo) ImGui::PopStyleColor();
            ImGui::EndDisabled();
        }
        ImGui::SetNextItemWidth(-1);
        int index = (s.value - s.low) / s.step;
        int steps = (s.high - s.low + s.step - 1) / s.step;
        std::string label = std::to_string(s.value) + "%%";
        if (ImGui::SliderInt("##level", &index, 0, steps, label.c_str(), ImGuiSliderFlags_NoInput)) {
            s.value = std::min(s.high, s.low + index * s.step);
            mark();
        }
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    ImGui::Spacing();
}

bool game()
{
    ImGui::BeginDisabled(model.locked);
    if (std::any_of(model.addons.begin(), model.addons.end(), [](const auto &a) { return !a.save_isolated; })) master();
    ImGui::EndDisabled();
    bool split = room() >= em(47) && !model.addons.empty();
    if (split) ImGui::BeginChild("Improvements", {room() * .52f, 0}, ImGuiChildFlags_NavFlattened);
    ImGui::BeginDisabled(model.locked);
    addons();
    ImGui::EndDisabled();
    preview_addons();
    bool close = extras(SettingsTab::Game);
    if (!model.balance.empty()) sliders(model.balance, false);
    if (split) {
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("Playback", {}, ImGuiChildFlags_NavFlattened);
    }
    close |= gameplay();
    sliders(model.stems, true);
    if (split) ImGui::EndChild();
    return close;
}

void tabs(SettingsTab &page)
{
    const char *names[] = {"Game", "Rendering", "Inputs"};
    float width = (room() - 2 * ImGui::GetStyle().ItemSpacing.x) / 3;
    for (int i = 0; i < 3; ++i) {
        if (i) ImGui::SameLine();
        bool active = i == static_cast<int>(page);
        if (tab(names[i], active, width)) page = static_cast<SettingsTab>(i);
    }
}
} // namespace

bool draw(SettingsTab &page)
{
    bool close = !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
                 (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false));
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    ImGui::Begin("Settings", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
    ImGui::BeginDisabled(model.locked);
    float width = room();
    controls::title_text("Settings");
    if (width > em(43) + ImGui::CalcTextSize(model.title.c_str()).x) {
        ImGui::SameLine(0, em(1));
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + em(.42f));
        ImGui::TextColored(muted, "%s", model.title.empty() ? port_console.game : model.title.c_str());
    }
    if (width > em(34)) ImGui::SameLine(width - em(21));
    presets();
    ImGui::EndDisabled();
    tabs(page);
    if (page != SettingsTab::Game || model.locked || host::manual_pause()) audio_stem_solo(-1);
    float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    ImGui::PushID(static_cast<int>(page));
    if (ImGui::BeginChild("Page", {0, -footer}, ImGuiChildFlags_NavFlattened)) {
        switch (page) {
        case SettingsTab::Game: close |= game(); break;
        case SettingsTab::Rendering:
            display();
            pacing();
            close |= extras(page);
            break;
        case SettingsTab::Inputs: close |= inputs(); break;
        }
    }
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::Separator();
    ImGui::BeginDisabled(model.locked);
    bool reset = ImGui::Button("Reset to Default");
    if (reset) {
        mark();
        model.defaults(true);
        model.output = host::resolution_index();
        rewind_set_enabled(0);
    }
    ImGui::EndDisabled();
    const char *hint = model.message.empty() ? "Done saves changes. Restart for balance and audio." : model.message.c_str();
    if (ImGui::CalcTextSize(hint).x + em(15) < width) {
        ImGui::SameLine(0, em(1));
        ImGui::TextColored(muted, "%s", hint);
    }
    ImGui::SameLine(ImGui::GetStyle().WindowPadding.x + width - em(5));
    ImGui::PushStyleColor(ImGuiCol_Button, teal);
    if (ImGui::Button("Done", {em(5), 0})) close = true;
    ImGui::PopStyleColor();
    ImGui::End();
    if (reset || page != SettingsTab::Game) preview_addons();
    if (!close) return true;
    audio_stem_solo(-1);
    if (save()) return false;
    model.command = -1;
    return true;
}
} // namespace customiser
