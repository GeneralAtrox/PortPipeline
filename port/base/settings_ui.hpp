// Settings and Online share the theme. Fonts belong to the current ImGui
// context, including when the live room and Settings overlap in time.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <string>
#include "third_party/imgui/imgui.h"

namespace settings_ui {
inline constexpr ImVec4 accent{0.39f, 0.86f, 0.80f, 1}, muted{0.65f, 0.70f, 0.78f, 1};
inline constexpr ImVec4 teal{0.04f, 0.39f, 0.37f, 1}, panel{0.093f, 0.115f, 0.154f, 1};
inline float em(float value) { return ImGui::GetFontSize() * value; }
inline float room() { return ImGui::GetContentRegionAvail().x; }
inline float scale(int w, int h) { return std::clamp(std::min(w / 1150.f, h / 750.f), 0.8f, 1.6f); }

inline void font(const char *file, float size)
{
    char root[MAX_PATH];
    UINT n = GetWindowsDirectoryA(root, MAX_PATH);
    auto *fonts = ImGui::GetIO().Fonts;
    if (n && n < MAX_PATH) {
        std::string path = std::string(root) + "/Fonts/" + file;
        if (GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES &&
            fonts->AddFontFromFileTTF(path.c_str(), size)) return;
    }
    fonts->AddFontDefault();
}

inline void init(float scale)
{
    constexpr ImVec4 control{0.099f, 0.122f, 0.165f, 1}, field{0.157f, 0.198f, 0.26f, 1};
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    font("segoeui.ttf", 18 * scale);
    font("seguisb.ttf", 19 * scale);
    font("seguisb.ttf", 31 * scale);
    ImGuiStyle &s = ImGui::GetStyle();
    s.WindowPadding = {22, 16};
    s.FramePadding = {9, 5};
    s.ItemSpacing = {10, 8};
    s.CellPadding = {7, 4};
    s.FrameRounding = s.GrabRounding = 5;
    s.Colors[ImGuiCol_WindowBg] = {0.055f, 0.071f, 0.10f, 1};
    s.Colors[ImGuiCol_TableHeaderBg] = s.Colors[ImGuiCol_Button] = s.Colors[ImGuiCol_PopupBg] = field;
    s.Colors[ImGuiCol_TableRowBg] = s.Colors[ImGuiCol_FrameBg] = control;
    s.Colors[ImGuiCol_TableRowBgAlt] = {0.082f, 0.102f, 0.14f, 1};
    s.Colors[ImGuiCol_CheckMark] = s.Colors[ImGuiCol_SliderGrab] = s.Colors[ImGuiCol_NavCursor] = accent;
    s.Colors[ImGuiCol_ButtonHovered] = s.Colors[ImGuiCol_HeaderHovered] = s.Colors[ImGuiCol_FrameBgHovered] = teal;
    s.Colors[ImGuiCol_TextDisabled] = muted;
    s.Colors[ImGuiCol_Header] = control;
    s.Colors[ImGuiCol_TitleBgActive] = teal;
    s.Colors[ImGuiCol_ModalWindowDimBg] = {0.01f, 0.02f, 0.035f, 0.72f};
    s.ScaleAllSizes(scale);
}

inline ImFont *bold() { return ImGui::GetIO().Fonts->Fonts[1]; }
inline ImFont *heading() { return ImGui::GetIO().Fonts->Fonts[2]; }

inline bool tab(const char *label, bool active, float width)
{
    ImGui::PushStyleColor(ImGuiCol_Button, active ? teal : panel);
    bool picked = ImGui::Button(label, {width, em(2.2f)});
    ImGui::PopStyleColor();
    return picked;
}

inline void card(float h, bool on)
{
    auto p = ImGui::GetCursorScreenPos();
    float w = room();
    auto color = on ? ImVec4{0.064f, 0.17f, 0.185f, 1} : panel;
    ImGui::GetWindowDrawList()->AddRectFilled(p, {p.x + w, p.y + h}, ImGui::GetColorU32(color), em(.45f));
    ImGui::GetWindowDrawList()->AddRectFilled(p, {p.x + em(.22f), p.y + h}, ImGui::GetColorU32(on ? accent : muted), em(.1f));
}
} // namespace settings_ui
