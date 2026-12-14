// Full-window Controls view. Use one scroll area so focus can move freely
// between the game and shortcut lists, including in small game windows.
#include <algorithm>
#include <cstring>
#include <SDL3/SDL.h>
#include "third_party/imgui/imgui.h"
#include "host.h"
#include "host_internal.hpp"
#include "controls.hpp"
#include "settings_ui.hpp"

namespace controls {
namespace {
constexpr ImVec4 accent{0.39f, 0.86f, 0.80f, 1}, muted{0.65f, 0.70f, 0.78f, 1};
constexpr ImVec4 panel{0.099f, 0.122f, 0.165f, 1}, field{0.157f, 0.198f, 0.26f, 1};
constexpr const char *tabs[] = {"Game Controls", "Keyboard", "Mouse"};
constexpr const char *defaults[] = {"Reset All to Defaults", "Reset Keyboard Defaults", "Reset Mouse Defaults"};
std::vector<Action> rows;
int tab, listening, pendingAlt;
std::string status, device;
bool connected;

float em(float units) { return ImGui::GetFontSize() * units; }
float room() { return ImGui::GetContentRegionAvail().x; }

void section(const char *text)
{
    ImGui::PushFont(settings_ui::bold());
    ImGui::TextColored(accent, "%s", text);
    ImGui::PopFont();
    ImGui::Spacing();
}

void note(const std::string &s)
{
    ImGui::PushStyleColor(ImGuiCol_Text, muted);
    ImGui::TextWrapped("%s", s.c_str());
    ImGui::PopStyleColor();
}

void pad_choice(unsigned id)
{
    if (id == ~0u) { ImGui::TextDisabled("-"); return; }
    char buf[256];
    const char *name = input_bind_get(id) ? input_bind_text(id, buf, sizeof buf) : "None";
    ImGui::SetNextItemWidth(-1);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, field);
    if (ImGui::BeginCombo("##pad", name, ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_HeightLarge)) {
        for (unsigned i = 0; i < input_source_count(); ++i) {
            bool on = i ? (input_bind_get(id) & (1u << i)) != 0 : !input_bind_get(id);
            if (ImGui::Selectable(i ? input_source_name(i) : "Clear all", on, ImGuiSelectableFlags_NoAutoClosePopups))
                input_bind_toggle(id, i);
        }
        ImGui::EndCombo();
    }
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", name);
}

void keys(const Action &a, int i)
{
    std::string key = binding(a, false);
    ImGui::TableNextColumn();
    if (tab == 0) {
        pad_choice(a.pad);
        ImGui::TableNextColumn();
        if (key.empty()) ImGui::TextDisabled("-");
        else ImGui::TextWrapped("%s", key.c_str());
        ImGui::TableNextColumn();
        std::string mouse = binding(a, true);
        if (mouse.empty()) ImGui::TextDisabled("-");
        else ImGui::TextWrapped("%s", mouse.c_str());
        return;
    }
    if (key.empty()) ImGui::PushStyleColor(ImGuiCol_Text, muted);
    if (ImGui::Button(key.empty() ? "Assign key" : key.c_str(), {-1, 0})) listening = i;
    if (key.empty()) ImGui::PopStyleColor();
    else if (ImGui::IsItemHovered()) ImGui::SetTooltip("Change %s", key.c_str());
    ImGui::TableNextColumn();
    ImGui::BeginDisabled(key.empty());
    if (ImGui::Button("Clear", {-1, 0})) clear(a), status = a.label + " cleared";
    ImGui::EndDisabled();
}

void action_table(int group)
{
    const char *title = group == 0 ? "Game actions" : group == 1 ? "Port shortcuts" : "Additional inputs";
    if (group == 2) {
        if (!ImGui::CollapsingHeader("Additional inputs", rows.front().cmd != Count ? ImGuiTreeNodeFlags_DefaultOpen : 0)) {
            note("Sticks, triggers and extra buttons");
            return;
        }
    } else section(title);
    const auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings;
    if (!ImGui::BeginTable(title, tab ? 3 : 4, flags | ImGuiTableFlags_PadOuterX)) return;
    ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch, tab ? 1.2f : 1.5f);
    if (!tab) ImGui::TableSetupColumn("Gamepad", ImGuiTableColumnFlags_WidthStretch, 0.85f);
    ImGui::TableSetupColumn(tab ? "Key" : "Keyboard", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    if (!tab) ImGui::TableSetupColumn("Mouse", ImGuiTableColumnFlags_WidthStretch, 0.88f);
    else ImGui::TableSetupColumn(" ", ImGuiTableColumnFlags_WidthFixed, em(3.8f));
    ImGui::PushStyleColor(ImGuiCol_Text, muted);
    ImGui::TableHeadersRow();
    ImGui::PopStyleColor();
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const Action &a = rows[i];
        if ((a.cmd != Count ? 1 : a.pad == ~0u ? 2 : 0) != group) continue;
        ImGui::PushID(i);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextWrapped("%s", a.label.c_str());
        keys(a, i);
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void mouse_buttons()
{
    section("Button assignments");
    for (int code : {-1, -2, -3, -6, -7, -4, -5}) {
        std::string name = source_name(code), current;
        for (const Action &a : rows)
            if (uses_mouse(a, code)) {
                if (!current.empty()) current += " / ";
                current += a.label;
            }
        ImGui::PushID(code);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(name.c_str());
        ImGui::SameLine(em(8.5f));
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##action", current.empty() ? "Unassigned" : current.c_str(), ImGuiComboFlags_HeightLarge)) {
            if (ImGui::Selectable("Unassigned", current.empty())) status = assign({}, code);
            int last = -1;
            for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
                const Action &a = rows[i];
                int g = a.cmd != Count ? 1 : a.pad == ~0u ? 2 : 0;
                if (g != last) {
                    ImGui::SeparatorText(g == 0 ? "Game actions" : g == 1 ? "Port shortcuts" : "Additional inputs");
                    last = g;
                }
                ImGui::PushID(i);
                if (ImGui::Selectable(a.label.c_str(), current == a.label)) status = assign(a, code);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::PopID();
        ImGui::Spacing();
    }
    note("Choose a game action or a port shortcut for each button. Wheel bindings trigger once per notch.");
}

void toggle(const char *label, int id)
{
    bool v = input_kbm_steer_get(id) != 0;
    if (ImGui::Checkbox(label, &v)) input_kbm_steer_set(id, v);
}

void mouse_motion()
{
    section("Motion");
    toggle("Mouse look with middle drag", KBM_LOOK);
    note("Leave the middle button unassigned to move the right stick. Click to centre it.");
    ImGui::Spacing();
    toggle("Map mouse movement to the left stick", KBM_STEER_ON);
    note("Active when the game requests mouse steering.");
    ImGui::Spacing();
    int value = input_kbm_steer_get(KBM_STEER_SENSITIVITY);
    ImGui::TextUnformatted("Sensitivity");
    ImGui::SameLine();
    ImGui::TextColored(accent, "%d / 10", value);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderInt("##sensitivity", &value, 1, 10, "", ImGuiSliderFlags_NoInput))
        input_kbm_steer_set(KBM_STEER_SENSITIVITY, value);
    toggle("Invert X", KBM_INVERT_X);
    ImGui::SameLine(em(8));
    toggle("Invert Y", KBM_STEER_INVERT);
    ImGui::Spacing();
    ImGui::Separator();
    section("Capture");
    toggle("Lock cursor while looking or steering", KBM_CAPTURE);
    bool keep = host::mouse_keep();
    if (ImGui::Checkbox("Keep game pointer inside the picture", &keep)) host::mouse_keep_set(keep);
}

void content()
{
    bool split = room() >= em(59);
    if (!ImGui::BeginTable("panels", split ? 2 : 1, ImGuiTableFlags_SizingStretchSame)) return;
    ImGui::TableNextColumn();
    if (tab == 2) mouse_buttons();
    else {
        if (rows.front().cmd == Count) action_table(0);
        ImGui::Spacing();
        if (tab == 0 && port_twin_available()) {
            bool twin = port_twin_get() != 0;
            if (ImGui::Checkbox("Twin-stick in fights", &twin)) port_twin_set(twin);
        }
        if (split || rows.front().cmd != Count) action_table(2);
    }
    ImGui::TableNextColumn();
    if (tab == 2) mouse_motion();
    else {
        action_table(1);
        if (!split && rows.front().cmd == Count) ImGui::Spacing(), action_table(2);
    }
    ImGui::EndTable();
}

void select_tab(int index)
{
    tab = (index + 3) % 3;
    status.clear();
}

void title()
{
    ImGui::TextColored(connected ? accent : muted, "%s", device.c_str());
    ImGui::Spacing();
    ImGui::PushFont(settings_ui::bold());
    float w = (room() - 2 * ImGui::GetStyle().ItemSpacing.x) / 3;
    for (int i = 0; i < 3; ++i) {
        if (i) ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, tab == i ? ImVec4{0.086f, 0.23f, 0.25f, 1} : panel);
        ImGui::PushStyleColor(ImGuiCol_Text, tab == i ? accent : muted);
        if (ImGui::Button(tabs[i], {w, em(2.35f)})) select_tab(i);
        ImGui::PopStyleColor(2);
        if (i == tab) {
            ImVec2 a = ImGui::GetItemRectMin(), z = ImGui::GetItemRectMax();
            ImGui::GetWindowDrawList()->AddLine({a.x + 3, z.y}, {z.x - 3, z.y}, ImGui::GetColorU32(accent), 2);
        }
    }
    ImGui::PopFont();
    ImGui::Spacing();
}

bool back() { return ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false); }
} // namespace

void title_text(const char *text)
{
    ImGui::PushFont(settings_ui::heading());
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}
void section_text(const char *text) { section(text); }

void set_device(const char *name)
{
    connected = name && *name;
    device = connected ? std::string("Gamepad    ") + name : "No gamepad connected";
}

void init_ui(float scale)
{
    settings_ui::init(scale);
    rows = actions();
    listening = -1;
    pendingAlt = 0;
    select_tab(0);
}

bool capture(const SDL_Event &e)
{
    if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST) pendingAlt = 0;
    if (listening < 0 || (e.type != SDL_EVENT_KEY_DOWN && e.type != SDL_EVENT_KEY_UP)) return false;
    if (e.key.repeat || !e.key.scancode) return true;
    int code = key_code(e);
    if (e.type == SDL_EVENT_KEY_DOWN && (code == SDL_SCANCODE_LALT || code == SDL_SCANCODE_RALT)) {
        pendingAlt = code; // wait for Alt+Enter or release of Alt alone
        return true;
    }
    if (e.type == SDL_EVENT_KEY_UP && pendingAlt != code) return false;
    if (code != SDL_SCANCODE_ESCAPE) status = assign(rows[listening], code);
    pendingAlt = 0;
    listening = -1;
    return true;
}

void draw()
{
    bool popup = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
    if (!popup && listening < 0) {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1) || (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_LeftArrow))) select_tab(tab - 1);
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1) || (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_RightArrow))) select_tab(tab + 1);
    }
    title();
    ImGui::PushID(tab);
    float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    if (ImGui::BeginChild("Bindings", {0, -footer})) content();
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::Separator();
    float width = room();
    if (ImGui::Button(defaults[tab])) reset(tab), status = "Defaults restored";
    const char *hint = tab == 1 ? "Select a key to rebind. A key in use moves to the new action." :
        tab == 0 ? "Select a gamepad button to change it." : "Changes apply when you close Settings.";
    const char *message = status.empty() ? hint : status.c_str();
    if (ImGui::GetItemRectMax().x + ImGui::CalcTextSize(message).x + em(3) < width) {
        ImGui::SameLine(0, em(1.2f));
        ImGui::TextColored(status.empty() ? muted : accent, "%s", message);
    }
    if (listening >= 0 && !ImGui::IsPopupOpen("Change key")) ImGui::OpenPopup("Change key");
    if (ImGui::BeginPopupModal("Change key", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        if (listening >= 0) {
            section(rows[listening].label.c_str());
            ImGui::TextUnformatted("Press any key...    Esc to cancel");
            ImGui::TextDisabled("A key in use will move here.");
            if (back() || ImGui::Button("Cancel")) listening = -1, pendingAlt = 0;
        }
        if (listening < 0) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}
} // namespace controls
