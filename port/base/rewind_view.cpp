// The Scrub screen's drawing (rewind_view.hpp). It reads the thumbnail history
// only; the one command it posts is Resume, and never while a match is on.
// Nearest existing: rewind_ui.cpp's own drawing and host_menu.cpp's online
// copy of it - two layouts that drifted apart, both replaced by this one.
#include <algorithm>
#include "rewind_view.hpp"
#include "present.h"
#include "frame_diag.h"
#include "rewind.h"
#include "settings_ui.hpp"
#include "host_internal.hpp"
#include "host.h"

namespace scrub_view {
namespace {
const ImVec4 accent{0.35f, 0.88f, 0.83f, 1};
}

void style()
{
    ImGuiStyle &s = ImGui::GetStyle();
    s.WindowPadding = {18, 14};
    s.FramePadding = {12, 6};
    s.FrameRounding = 4;
    s.Colors[ImGuiCol_WindowBg] = {0.055f, 0.073f, 0.10f, 1};
    s.Colors[ImGuiCol_SliderGrab] = accent;
    settings_ui::font("segoeui.ttf", 17);
}

bool View::create()
{
    D3D11_TEXTURE2D_DESC d{};
    d.Width = THUMB_W, d.Height = THUMB_H;
    d.ArraySize = d.MipLevels = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g_gfx.dev->CreateTexture2D(&d, nullptr, &tex)) ||
        FAILED(g_gfx.dev->CreateShaderResourceView(tex, nullptr, &image))) return false;
    const int n = frame_history_count();
    index = n - 1, uploaded = -1, oldest = -1;
    for (int i = n - 1; rewind_available(1) && i >= 0; --i) {
        const auto *f = frame_history(i, nullptr);
        if (frame_history(0, nullptr)->time_ms - f->time_ms > rewind_seconds() * 1000u) continue;
        if (!f->visual_only && rewind_checkpoint(f->vb)) { oldest = i; break; }
    }
    return true;
}

void View::release()
{
    if (image) image->Release();
    if (tex) tex->Release();
    image = nullptr;
    tex = nullptr;
}

bool View::draw(bool online)
{
    const int n = frame_history_count();
    if (!n) return false;
    bool open = true;
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(size);
    ImGui::Begin("Frame history", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_F6, false)) open = false;
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) --index;
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) ++index;
    index = std::clamp(index, 0, n - 1);
    const u64 now = frame_history(0, nullptr)->time_ms;
    const double span = (now - frame_history(n - 1, nullptr)->time_ms) / 1000.0;
    ImGui::TextColored(accent, "%s    /    Scrub %.1f s", !online || host::manual_pause() ? "PAUSED" : "ONLINE", span);
    ImGui::SameLine();
    ImGui::TextDisabled("    %s", port_console.game);
    ImGui::Separator();

    // The picture takes what the bottom panel leaves, so the bar stays at the bottom in any window.
    const float pad = ImGui::GetStyle().WindowPadding.y, gap = ImGui::GetStyle().ItemSpacing.y;
    const float tall = panel > 0 ? panel : ImGui::GetFrameHeightWithSpacing() * 8;
    const float above = ImGui::GetCursorPosY(), width = ImGui::GetContentRegionAvail().x;
    const float below = std::max(above + 60.f + gap, size.y - pad - tall);
    int age = n - 1 - index;
    const u32 *pixels = nullptr;
    const FrameInfo *f = frame_history(age, &pixels);
    if (uploaded != index) {
        g_gfx.ctx->UpdateSubresource(tex, 0, nullptr, pixels, THUMB_W * 4, 0);
        uploaded = index;
    }
    const float height = below - above - gap;
    const float aspect = f->sw && f->w ? (4.f / 3.f) * static_cast<float>(f->w) / static_cast<float>(f->sw) : 16.f / 9.f;
    const float w = std::min(width, height * aspect);
    ImGui::SetCursorPos({ImGui::GetCursorPosX() + (width - w) * 0.5f, above + (height - w / aspect) * 0.5f});
    ImGui::Image(reinterpret_cast<ImTextureID>(image), {w, w / aspect});

    ImGui::SetCursorPosY(below);
    const double back = (now - f->time_ms) / 1000.0;
    ImGui::TextColored(accent, "%s%.1f s", back ? "-" : "", back);
    ImGui::SameLine();
    ImGui::Text("    Frame %u    /    VBlank %u", f->frame, f->vb);
    ImGui::SameLine();
    ImGui::TextDisabled("    %d of %d    |    Left / Right to step", index + 1, n);
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderInt("##history", &index, 0, n - 1, "", ImGuiSliderFlags_NoInput);
    ImGui::TextDisabled("%s%.1f s", span ? "-" : "", span);
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize("0.0 s").x);
    ImGui::TextDisabled("0.0 s");
    if (online) ImGui::TextDisabled("Online: history is read only, the match is not changed");
    else if (!rewind_available(1))
        ImGui::TextDisabled("%s", rewind_supported() ? "Enable Gameplay Rewind in Settings > Game to resume here."
                                                     : "Gameplay Rewind unavailable for this game");
    else if (oldest < 0) ImGui::TextDisabled("Waiting for the first gameplay checkpoint");
    else ImGui::TextColored(accent, "Resume available from -%.1f s to now",
                            (now - frame_history(std::min(oldest, n - 1), nullptr)->time_ms) / 1000.0);
    ImGui::Text("%.1f fps     Make p50 / p99   %.2f / %.2f ms     Draws   %llu     Lock   %.2f%%",
                f->play.fps, f->play.make.p50, f->play.make.p99, f->kit.draws_frame, f->lock.pct);
    ImGui::Text("Audio peak   %.3f     Clipped   %llu     Gaps   %llu     Underruns   %llu",
                f->sound.peak, f->sound.clipped, f->sound.gaps, f->kit.underruns);
    ImGui::Separator();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.04f, 0.42f, 0.39f, 1});
    if (ImGui::Button("Dump this frame") || ImGui::IsKeyPressed(ImGuiKey_F9))
        result = scene_history_dump(age) ? (host_headless() ? "Scene saved" : "Agent prompt copied") : "Check log for dump status";
    const ImVec2 at_button = ImGui::GetItemRectMin();
    button = {at_button.x + 10, at_button.y + 10};
    ImGui::PopStyleColor();
    if (!online && rewind_available(1)) {
        const u32 vb = age > oldest || f->visual_only ? 0 : rewind_checkpoint(f->vb);
        ImGui::SameLine();
        ImGui::BeginDisabled(!vb);
        if (ImGui::Button("Resume here")) rewind_resume(vb), open = false;
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (vb) {
            int at = age;
            while (at < n && frame_history(at, nullptr)->vb > vb) ++at;
            if (at < n && !frame_history(at, nullptr)->visual_only)
                ImGui::TextDisabled("at -%.1f s", (now - frame_history(at, nullptr)->time_ms) / 1000.0);
            else ImGui::TextDisabled("at frame %u", vb);
        }
        else ImGui::TextDisabled("Outside gameplay history");
    }
    ImGui::SameLine();
    if (ImGui::Button("Return to game")) open = false;
    ImGui::TextColored(accent, "%s", *result ? result : " ");
    panel = ImGui::GetCursorPosY() - below - gap;
    ImGui::End();
    return open;
}
}
