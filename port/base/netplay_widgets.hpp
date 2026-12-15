/* The Online panel's widgets. Part of netplay_ui.cpp: included once, inside its anonymous namespace, after the
 * panel's state (they use notice, copied_id and copied_until). */
#pragma once

void copy_value(const char *label, const char *value)
{
    ImGui::PushID(label);
    ImGui::TextDisabled("%s", label);
    ImGuiID id = ImGui::GetID("copy");
    bool copied = copied_id == id && ImGui::GetTime() < copied_until;
    float width = em(5);
    bool inline_copy = room() > ImGui::CalcTextSize(value).x + width + em(1);
    if (inline_copy) ImGui::AlignTextToFramePadding();
    ImGui::TextWrapped("%s", value);
    if (inline_copy) ImGui::SameLine(0, em(.75f));
    if (ImGui::Button(copied ? "Copied###copy" : "Copy###copy", {width, 0})) {
        ImGui::SetClipboardText(value);
        copied_id = id;
        copied_until = ImGui::GetTime() + 1.5;
    }
    ImGui::PopID();
}

template<size_t N>
bool entry(const char *label, const char *hint, char (&text)[N])
{
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(-em(5) - ImGui::GetStyle().ItemSpacing.x);
    bool enter = ImGui::InputTextWithHint("##code", hint, text, N, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Paste", {em(5), 0})) {
        if (const char *s = ImGui::GetClipboardText()) {
            auto value = host::trim(s);
            if (value.size() < N) std::snprintf(text, N, "%s", value.c_str());
            else std::snprintf(notice, sizeof notice, "The pasted text is too long.");
        }
    }
    ImGui::PopID();
    return enter;
}

bool primary(const char *label, bool enabled = true)
{
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, teal);
    bool click = ImGui::Button(label, {0, em(1.9f)});
    ImGui::PopStyleColor();
    ImGui::EndDisabled();
    return click;
}

void banner(const char *title, const char *detail)
{
    float w = room(), inset = em(.95f);
    auto pos = ImGui::GetCursorScreenPos();
    float h = em(3.1f) + ImGui::CalcTextSize(detail, nullptr, false, w - 2 * inset).y;
    card(h, true);
    ImGui::SetCursorScreenPos({pos.x + inset, pos.y + em(.55f)});
    ImGui::PushFont(bold());
    ImGui::TextColored(accent, "%s", title);
    ImGui::PopFont();
    ImGui::SetCursorScreenPos({pos.x + inset, pos.y + em(2.25f)});
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w - 2 * inset);
    ImGui::TextDisabled("%s", detail);
    ImGui::PopTextWrapPos();
    ImGui::SetCursorScreenPos({pos.x, pos.y + h});
    ImGui::Dummy({0, em(.25f)});
}
