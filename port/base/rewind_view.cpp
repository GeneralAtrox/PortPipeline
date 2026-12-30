// The Scrub screen's drawing (rewind_view.hpp). It reads the thumbnail history
// only; the one command it posts is Resume, and never while a match is on.
// Nearest existing: rewind_ui.cpp's own drawing and host_menu.cpp's online
// copy of it - two layouts that drifted apart, both replaced by this one.
#include <algorithm>
#include "rewind_view.hpp"
#include "present.h"
#include "frame_diag.h"
#include "rewind.h"
#include "rewind_preview.h"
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
    if (rewind_preview_opens_at()) choose(rewind_preview_opens_at());
    result = rewind_preview_note();
    for (int i = n - 1; rewind_available(1) && i >= 0; --i) {
        const auto *f = frame_history(i, nullptr);
        if (frame_history(0, nullptr)->time_ms - f->time_ms > rewind_seconds() * 1000u) continue;
        if (!f->visual_only && rewind_checkpoint(f->vb)) { oldest = i; break; }
    }
    return true;
}

void View::choose(u32 vb)
{
    const int n = frame_history_count();
    int age = 0;
    while (age + 1 < n) {
        const auto *f = frame_history(age, nullptr);
        if (f->vb <= vb) break;
        ++age;
    }
    index = exact_index = n - 1 - age;
    exact = vb;
}

// Alt and the buttons step rebuilt guest frames where the console can
// supply them. Otherwise they follow the same timeline as the arrows.
void View::step(int dir, u32 vb)
{
    if (!console_scrub_ops) { index += dir; return; }
    const FrameInfo *beside = frame_diag_recent_at(vb, 0, nullptr) ? frame_diag_recent_at(vb, dir, nullptr) : nullptr;
    if (beside) choose(beside->vb);
    else rewind_preview_step(vb, dir);
}

void View::step_buttons(u32 vb)
{
    const FrameInfo *last = frame_diag_recent(0, nullptr);
    const bool known = frame_diag_recent_at(vb, 0, nullptr) != nullptr;
    const bool back = !console_scrub_ops ? index > 0 : (known && frame_diag_recent_at(vb, -1, nullptr)) || rewind_preview_reaches(vb - 1);
    const bool on = !console_scrub_ops ? index + 1 < frame_history_count() : (last && vb < last->vb) && (known || rewind_preview_reaches(vb + 1));
    const bool alt = ImGui::GetIO().KeyAlt;
    ImGui::SameLine();
    ImGui::BeginDisabled(!back);
    if (ImGui::SmallButton("< -1f") || (back && alt && ImGui::IsKeyPressed(ImGuiKey_LeftArrow))) step(-1, vb);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!on);
    if (ImGui::SmallButton("+1f >") || (on && alt && ImGui::IsKeyPressed(ImGuiKey_RightArrow))) step(1, vb);
    ImGui::EndDisabled();
}

void View::release()
{
    if (image) image->Release();
    if (tex) tex->Release();
    image = nullptr;
    tex = nullptr;
}

// The pointer over the native frame: hover outlines the layer under it, a click locks it, Ctrl+click adds, the wheel or
// [ ] steps through the draws overlapping at that pixel, P shows the draw-id map, right click clears.
void View::pick(ImVec2 min, ImVec2 size)
{
    const ImVec2 m = ImGui::GetMousePos();
    const int fx = static_cast<int>((m.x - min.x) / size.x * static_cast<float>(g_gfx.frame_w));
    const int fy = static_cast<int>((m.y - min.y) / size.y * static_cast<float>(g_gfx.frame_h));
    if (fx != hover_x || fy != hover_y) {
        hover_x = fx, hover_y = fy, layer = 0;
        scrub_pick_probe(fx, fy, &hit);
    }
    const float wheel = ImGui::GetIO().MouseWheel;
    if (wheel != 0 && hit.count) layer = (layer + (wheel < 0 ? 1 : -1) + static_cast<int>(hit.count)) % static_cast<int>(hit.count);
    if (ImGui::IsKeyPressed(ImGuiKey_RightBracket) && hit.count) layer = (layer + 1) % static_cast<int>(hit.count);
    if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket) && hit.count) layer = (layer + static_cast<int>(hit.count) - 1) % static_cast<int>(hit.count);
    if (ImGui::IsKeyPressed(ImGuiKey_P, false)) idmap = !idmap;
    scrub_pick_hover(hit.count ? hit.layer[layer].draw_id : 0);
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) scrub_pick_select(fx, fy, layer, ImGui::GetIO().KeyCtrl);
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) scrub_pick_select_clear();
}

void View::pick_card(int age)
{
    if (!rewind_preview_native(age)) {
        const u32 vb = rewind_preview_vblank(age);
        ImGui::TextDisabled("%s", rewind_preview_reaches(vb) ? "Thumbnail. Rest here to rebuild this frame at full resolution and pick its pixels" :
                            rewind_preview_supported() ? "Before the first gameplay checkpoint: this frame has only its thumbnail" :
                                                         "Pixel picking is on the newest frame; older frames show their thumbnail");
        return;
    }
    const ScrubDrawInfo *d = scrub_pick_draw_info(hit.count ? hit.layer[layer].draw_id : 0);
    if (!d) {
        ImGui::TextDisabled("Hover a model or effect; click locks it, Ctrl+click adds, wheel or [ ] cycles layers, P draw ids, right click clears");
        return;
    }
    ImGui::TextColored(accent, "Draw #%u  %s  layer %d of %u  (%d, %d)", d->draw_id, scrub_pass_name(d->pass_type), layer + 1, hit.count, hover_x, hover_y);
    ImGui::SameLine();
    ImGui::Text("   %u px   prim %u   %u tris   VS %08x  PS %08x   %u selected", d->pixel_count, d->prim, d->tri_count, d->shader_vs_hash,
                d->shader_ps_hash, scrub_pick_selected_count());
    if (d->wide[0] || d->vpath[0]) {
        ImGui::SameLine();
        ImGui::TextDisabled("   %s   %s", d->vpath, d->wide);
    }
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
    index = std::clamp(index, 0, n - 1);
    if (!ImGui::GetIO().KeyAlt) {
        const int dir = int(ImGui::IsKeyPressed(ImGuiKey_RightArrow)) - int(ImGui::IsKeyPressed(ImGuiKey_LeftArrow));
        if (dir) {
            const auto time_at = [n](int i) { return frame_history(n - 1 - i, nullptr)->time_ms; };
            const u64 start = time_at(index);
            while (index + dir >= 0 && index + dir < n) {
                index += dir;
                if (!ImGui::GetIO().KeyShift) break;
                const u64 t = time_at(index);
                if ((dir > 0 ? t - start : start - t) >= 1000) break;
            }
        }
    }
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
    if (index != exact_index || online) exact = 0;
    const u32 vb_shown = exact ? exact : f->vb;
    const FrameInfo *beside = nullptr; // the exact frame's own numbers and thumbnail, while it is among the last sixteen
    if (exact) {
        const u32 *own = nullptr;
        beside = frame_diag_recent_at(exact, 0, &own);
        if (own) pixels = own;
    }
    rewind_preview_select(age, exact);
    if (uploaded != index || uploaded_vb != vb_shown) {
        uploaded_vb = vb_shown;
        g_gfx.ctx->UpdateSubresource(tex, 0, nullptr, pixels, THUMB_W * 4, 0);
        uploaded = index;
    }
    const float height = below - above - gap;
    const bool native = rewind_preview_native(age);
    const float aspect = native ? static_cast<float>(g_gfx.frame_w) / static_cast<float>(g_gfx.frame_h) :
                         f->sw && f->w ? (4.f / 3.f) * static_cast<float>(f->w) / static_cast<float>(f->sw) : 16.f / 9.f;
    const float w = std::min(width, height * aspect);
    ImGui::SetCursorPos({ImGui::GetCursorPosX() + (width - w) * 0.5f, above + (height - w / aspect) * 0.5f});
    ID3D11ShaderResourceView *shown = native ? scrub_pick_overlay(idmap ? 1 : 0) : nullptr;
    ImGui::Image(reinterpret_cast<ImTextureID>(shown ? shown : image), {w, w / aspect});
    const bool preview = open && !online && !native && !f->visual_only && !host_headless();
    if (preview && ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        const ImVec2 m = ImGui::GetMousePos(), pos = ImGui::GetItemRectMin(), extent = ImGui::GetItemRectSize();
        rewind_preview_pick(vb_shown, (m.x - pos.x) / extent.x, (m.y - pos.y) / extent.y);
    }
    if (shown && ImGui::IsItemHovered()) pick(ImGui::GetItemRectMin(), ImGui::GetItemRectSize());
    else if (hover_x >= 0) { // the pointer left the frame: its hover outline goes, re-entry probes again
        hover_x = hover_y = -1, layer = 0, hit = {};
        scrub_pick_hover(0);
    }

    ImGui::SetCursorPosY(below);
    const double back = (now - (beside ? beside : f)->time_ms) / 1000.0;
    ImGui::TextColored(accent, "%s%.1f s", back ? "-" : "", back);
    ImGui::SameLine();
    if (exact && !beside && exact != f->vb) ImGui::Text("    VBlank %u", exact);
    else ImGui::Text("    Frame %u    /    VBlank %u", (beside ? beside : f)->frame, vb_shown);
    ImGui::SameLine();
    ImGui::TextDisabled("    %d of %d    |    Left / Right 1 frame, Shift 1 s", index + 1, n);
    if (!online) step_buttons(vb_shown);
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
    pick_card(age);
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
        const u32 vb = f->visual_only ? 0 : rewind_checkpoint(f->vb);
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
    if (open && preview && !ImGui::IsAnyItemActive() && index == n - 1 - age) rewind_preview_settle(vb_shown);
    if (rewind_preview_pending()) { // the game rebuilds it, then this screen opens again on it (rewind_preview.c)
        result = "Rebuilding this frame...";
        open = false;
    }
    ImGui::TextColored(accent, "%s", *result ? result : " ");
    panel = ImGui::GetCursorPosY() - below - gap;
    ImGui::End();
    return open;
}
}
