// Like the level editor, owns the window and the immediate context only
// while play is paused. The headless shot exercises the same ImGui button.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <SDL3/SDL.h>
#include "third_party/imgui/imgui.h"
#include "third_party/imgui/imgui_impl_dx11.h"
#include "third_party/imgui/imgui_impl_sdl3.h"
#include "present.h"
#include "frame_diag.h"
#include "rewind.h"
#include "netplay_ui.h"
#include "settings_ui.hpp"
#include "host_internal.hpp"
#include "host.h"

namespace level_ed { void shot(ID3D11RenderTargetView *, const char *); }

namespace {
struct Scrub {
    ID3D11Texture2D *tex = nullptr;
    ID3D11ShaderResourceView *view = nullptr;
    ID3D11RenderTargetView *offscreen = nullptr;
    int index = 0, uploaded = -1, n = frame_history_count(), oldest = -1;
    ImVec2 button;
    bool open = true;
    const char *result = "";

    ~Scrub()
    {
        if (view) view->Release();
        if (tex) tex->Release();
        if (offscreen) offscreen->Release();
    }

    bool init(bool test)
    {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = THUMB_W, d.Height = THUMB_H;
        d.ArraySize = d.MipLevels = d.SampleDesc.Count = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(g_gfx.dev->CreateTexture2D(&d, nullptr, &tex)) ||
            FAILED(g_gfx.dev->CreateShaderResourceView(tex, nullptr, &view))) return false;
        if (test) {
            d.Width = 1100, d.Height = 720;
            d.BindFlags = D3D11_BIND_RENDER_TARGET;
            ID3D11Texture2D *dst = nullptr;
            if (FAILED(g_gfx.dev->CreateTexture2D(&d, nullptr, &dst))) return false;
            HRESULT hr = g_gfx.dev->CreateRenderTargetView(dst, nullptr, &offscreen);
            dst->Release();
            if (FAILED(hr)) return false;
        }
        index = test ? 0 : n-1;
        for (int i = n - 1; i >= 0; --i) {
            const auto *f = frame_history(i, nullptr);
            if (frame_history(0, nullptr)->time_ms - f->time_ms > rewind_seconds() * 1000u) continue;
            if (!f->visual_only && rewind_checkpoint(f->vb)) { oldest = i; break; }
        }
        return true;
    }

    void draw()
    {
        const ImVec2 size = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(size);
        ImGui::Begin("Frame history", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) open = false;
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) index = std::max(index-1, 0);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) index = std::min(index+1, n-1);
        int age = n-1-index;
        const u32 *pixels = nullptr;
        const FrameInfo *f = frame_history(age, &pixels);
        if (uploaded != index) {
            g_gfx.ctx->UpdateSubresource(tex, 0, nullptr, pixels, THUMB_W*4, 0);
            uploaded = index;
        }
        const ImVec4 accent{0.35f, 0.88f, 0.83f, 1};
        const u64 now = frame_history(0, nullptr)->time_ms;
        double back = (now - f->time_ms) / 1000.0;
        double span = (now - frame_history(n-1, nullptr)->time_ms) / 1000.0;
        ImGui::TextColored(accent, "PAUSED    /    Scrub %.1f s", span);
        ImGui::SameLine();
        ImGui::TextDisabled("    %s", port_console.game);
        ImGui::Separator();
        float width = ImGui::GetContentRegionAvail().x;
        float height = std::max(60.f, ImGui::GetContentRegionAvail().y-248.f-ImGui::GetFrameHeightWithSpacing());
        float aspect = f->sw && f->w ? (4.f/3.f)*static_cast<float>(f->w)/static_cast<float>(f->sw) : 16.f/9.f;
        float w = std::min(width, height*aspect);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX()+(width-w)*0.5f);
        ImGui::Image(reinterpret_cast<ImTextureID>(view), {w, w/aspect});
        ImGui::Spacing();
        ImGui::TextColored(accent, "%s%.1f s", back ? "-" : "", back);
        ImGui::SameLine();
        ImGui::Text("    Frame %u    /    VBlank %u", f->frame, f->vb);
        ImGui::SameLine();
        ImGui::TextDisabled("    %d of %d    |    Left / Right to step", index+1, n);
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderInt("##history", &index, 0, n-1, "", ImGuiSliderFlags_NoInput);
        ImGui::TextDisabled("%s%.1f s", span ? "-" : "", span);
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize("0.0 s").x);
        ImGui::TextDisabled("0.0 s");
        if (!rewind_available(1))
            ImGui::TextDisabled("%s", rewind_supported() ? "Enable Gameplay Rewind in Settings > Game to resume here."
                                                         : "Gameplay Rewind unavailable for this game");
        else if (oldest < 0) ImGui::TextDisabled("Waiting for the first gameplay checkpoint");
        else ImGui::TextColored(accent, "Resume available from -%.1f s to now",
                                (now - frame_history(oldest, nullptr)->time_ms) / 1000.0);
        ImGui::Text("%.1f fps     Make p50 / p99   %.2f / %.2f ms     Draws   %llu     Lock   %.2f%%",
                    f->play.fps, f->play.make.p50, f->play.make.p99, f->kit.draws_frame, f->lock.pct);
        ImGui::Text("Audio peak   %.3f     Clipped   %llu     Gaps   %llu     Underruns   %llu",
                    f->sound.peak, f->sound.clipped, f->sound.gaps, f->kit.underruns);
        ImGui::Separator();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.04f, 0.42f, 0.39f, 1});
        if (ImGui::Button("Dump this frame") || ImGui::IsKeyPressed(ImGuiKey_F9))
            result = scene_history_dump(age) ? (host_headless() ? "Scene saved" : "Agent prompt copied") : "Check log for dump status";
        ImVec2 pos = ImGui::GetItemRectMin();
        button = {pos.x+10, pos.y+10};
        ImGui::PopStyleColor();
        u32 vb = age > oldest || f->visual_only ? 0 : rewind_checkpoint(f->vb);
        if (rewind_available(1)) {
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
        ImGui::TextColored(accent, "%s", result);
        ImGui::End();
    }
};
}

static void overlay(void *window, void (*event)(const void *), const char *shot, bool online, SDL_Event &closing)
{
    SDL_Window *win = static_cast<SDL_Window *>(window);
    if (!g_gfx.dev || (!shot && (!win || !g_gfx.swap)) || ImGui::GetCurrentContext()) return;
    Scrub s;
    if ((!online && !s.n) || !s.init(shot != nullptr)) {
        port_log("rewind: no frame history available\n");
        return;
    }
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    if (shot) {
        ImGui::GetPlatformIO().Platform_GetClipboardTextFn = nullptr;
        ImGui::GetPlatformIO().Platform_SetClipboardTextFn = nullptr;
    }
    if (online) {
        int w = 1100, h = 720;
        if (!shot) SDL_GetWindowSize(win, &w, &h);
        settings_ui::init(settings_ui::scale(w, h));
    } else {
        ImGuiStyle &style = ImGui::GetStyle();
        style.WindowPadding = {18, 14};
        style.FramePadding = {12, 6};
        style.FrameRounding = 4;
        style.Colors[ImGuiCol_WindowBg] = {0.055f, 0.073f, 0.10f, 1};
        style.Colors[ImGuiCol_SliderGrab] = {0.35f, 0.88f, 0.83f, 1};
        settings_ui::font("segoeui.ttf", 17);
    }
    bool platform = !shot && ImGui_ImplSDL3_InitForD3D(win);
    if (online && platform) ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll);
    bool renderer = (platform || shot) && ImGui_ImplDX11_Init(g_gfx.dev, g_gfx.ctx);
    ID3D11RenderTargetView *old[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    ID3D11DepthStencilView *depth = nullptr;
    if (shot) g_gfx.ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, old, &depth);
    // The pointer is the player's, as on the Settings screen: no relative mode, keep-pointer clip or hidden game cursor,
    // and a focus change under the overlay does not take it back.
    input_kbm_menu_open(1);
    host::mouse_capture_sync();
    for (int step = 0; renderer && s.open; step++) {
        if (online && !shot && np_ui_connecting()) {
            NpSession *session = nullptr;
            np_live_poll(&session, nullptr);
            if (!np_ui_wanted()) break;
        }
        if (platform) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                ImGui_ImplSDL3_ProcessEvent(&e);
                if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                    closing = e;
                    break;
                }
                if (e.type >= SDL_EVENT_WINDOW_FIRST && e.type <= SDL_EVENT_WINDOW_LAST) event(&e);
            }
            if (closing.type) break;
            if (SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED) {
                SDL_WaitEventTimeout(nullptr, 100);
                continue;
            }
        }
        ImGui_ImplDX11_NewFrame();
        if (platform) ImGui_ImplSDL3_NewFrame();
        else {
            io.DisplaySize = {1100, 720};
            io.DeltaTime = 1.f/60;
            if (!online && step == 1) io.AddMousePosEvent(s.button.x, s.button.y);
            if (!online && (step == 2 || step == 3)) io.AddMouseButtonEvent(0, step == 2);
        }
        ImGui::NewFrame();
        if (online) s.open = np_ui_draw(shot != nullptr) != 0;
        else s.draw();
        ImGui::Render();
        ID3D11RenderTargetView *rtv = shot ? s.offscreen : gfx_back_rtv();
        if (!rtv) break;
        g_gfx.ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (shot) {
            if (step == 4) {
                level_ed::shot(rtv, shot);
                if (!online) port_log("scrub: %d frames, %s\n", s.n, s.result);
                break;
            }
        } else if (FAILED(g_gfx.swap->Present(1, 0))) break;
    }
    g_gfx.ctx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, old, depth);
    for (auto *p : old) if (p) p->Release();
    if (depth) depth->Release();
    input_kbm_menu_open(host::manual_pause() || host::controls_wanted()); // gfx_pump's next sync gives the mouse back
    if (renderer) ImGui_ImplDX11_Shutdown();
    if (platform) {
        // The backend captures while a button is dragged (over 1 pixel) and lets go a frame after the release; the click
        // that closes the overlay ends the loop first, and the window kept every click from the title bar until Alt+Tab.
        SDL_CaptureMouse(false);
        ImGui_ImplSDL3_Shutdown();
    }
    ImGui::DestroyContext();
}

extern "C" void rewind_ui(void *window, void (*event)(const void *), const char *shot)
{
    SDL_Event closing{};
    overlay(window, event, shot, false, closing);
    if (closing.type) event(&closing); // release ImGui and Scrub's textures before port_exit
}

// menu: waits for an actual entry point, so a missing or disabled game
// hook produces no capture. Plain paths retain the original Join snapshot.
static const char *capture_path;
extern "C" void np_ui_capture(const char *path) { capture_path = path; }
extern "C" int np_ui_menu_shot()
{
    return capture_path && g_gfx.headless && !std::strncmp(capture_path, "menu:", 5);
}

extern "C" void np_ui_capture_frame()
{
    if (!capture_path || !g_gfx.headless) return;
    bool menu = np_ui_menu_shot() != 0;
    if (menu && !np_ui_wanted()) return;
    np_ui_modal(menu ? capture_path + 5 : capture_path);
    capture_path = nullptr;
}

extern "C" void np_ui_run(void *window, void (*event)(const void *), const char *shot)
{
    SDL_Event closing{};
    if (shot && !np_ui_wanted()) {
        bool host = !std::strncmp(shot, "host:", 5);
        if (host) shot += 5;
        np_ui_request(!host);
    }
    overlay(window, event, shot, true, closing);
    np_ui_done();
    if (closing.type) event(&closing);
}

// Active rooms use a separate context. Build draw data on the window
// thread and consume it under the graphics lock on either present path.
namespace {
ImGuiContext *status;
bool ready;
}

extern "C" void np_ui_shutdown()
{
    if (!status) return;
    auto *old = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(status);
    ImGui_ImplDX11_Shutdown();
    SDL_CaptureMouse(false); // as overlay(): a click that closes it leaves the capture
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext(status);
    status = nullptr;
    input_kbm_menu_open(host::manual_pause() || host::controls_wanted());
    ready = false;
    ImGui::SetCurrentContext(old);
}

extern "C" int np_ui_event(const void *event)
{
    if (!status) return 0;
    const auto *e = static_cast<const SDL_Event *>(event);
    gfx_lock();
    auto *old = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(status);
    ImGui_ImplSDL3_ProcessEvent(e);
    ImGui::SetCurrentContext(old);
    gfx_unlock();
    return e->type != SDL_EVENT_QUIT && (e->type < SDL_EVENT_WINDOW_FIRST || e->type > SDL_EVENT_WINDOW_LAST);
}

extern "C" void np_ui_status(void *window)
{
    if (!status && (!np_ui_playing() || !np_ui_wanted())) return;
    gfx_lock();
    if (!np_ui_playing() || !np_ui_wanted()) {
        np_ui_shutdown();
        gfx_unlock();
        return;
    }
    auto *old = ImGui::GetCurrentContext();
    if (!status) {
        status = ImGui::CreateContext();
        ImGui::SetCurrentContext(status);
        int w = 0, h = 0;
        SDL_GetWindowSize(static_cast<SDL_Window *>(window), &w, &h);
        settings_ui::init(settings_ui::scale(w, h));
        bool platform = ImGui_ImplSDL3_InitForD3D(static_cast<SDL_Window *>(window));
        if (!platform || !ImGui_ImplDX11_Init(g_gfx.dev, g_gfx.ctx)) {
            if (platform) ImGui_ImplSDL3_Shutdown();
            ImGui::DestroyContext(status);
            status = nullptr;
            ImGui::SetCurrentContext(old);
            np_ui_done();
            gfx_unlock();
            return;
        }
        ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll);
        input_kbm_menu_open(1);
    }
    ImGui::SetCurrentContext(status);
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    ready = np_ui_draw(0) != 0;
    ImGui::Render();
    ImGui::SetCurrentContext(old);
    if (!ready) { np_ui_shutdown(); np_ui_done(); }
    gfx_unlock();
}

extern "C" void np_ui_present()
{
    if (!ready) return;
    auto *old = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(status);
    auto *rtv = gfx_back_rtv();
    g_gfx.ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g_gfx.ctx->OMSetRenderTargets(0, nullptr, nullptr);
    ImGui::SetCurrentContext(old);
}
