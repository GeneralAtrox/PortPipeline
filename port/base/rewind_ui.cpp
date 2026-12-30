// Like the level editor, owns the window and the immediate context only
// while play is paused. The headless shot exercises the same ImGui button.
#include <cstdio>
#include <algorithm>
#include <cstring>
#include <SDL3/SDL.h>
#include "third_party/imgui/imgui.h"
#include "third_party/imgui/imgui_impl_dx11.h"
#include "third_party/imgui/imgui_impl_sdl3.h"
#include "input_imgui.hpp"
#include "rewind_view.hpp"
#include "scrub_pick.h"
#include "present.h"
#include "frame_diag.h"
#include "rewind.h"
#include "rewind_preview.h"
#include "netplay_ui.h"
#include "settings_ui.hpp"
#include "host_internal.hpp"
#include "host.h"

namespace level_ed { void shot(ID3D11RenderTargetView *, const char *); }

namespace {
struct Scrub {
    scrub_view::View view;
    ID3D11RenderTargetView *offscreen = nullptr;
    bool open = true;

    ~Scrub()
    {
        view.release();
        if (offscreen) offscreen->Release();
    }

    bool init(bool test)
    {
        if (!view.create()) return false;
        if (!test) return true;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = 1100, d.Height = 720;
        d.ArraySize = d.MipLevels = d.SampleDesc.Count = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        ID3D11Texture2D *dst = nullptr;
        if (FAILED(g_gfx.dev->CreateTexture2D(&d, nullptr, &dst))) return false;
        HRESULT hr = g_gfx.dev->CreateRenderTargetView(dst, nullptr, &offscreen);
        dst->Release();
        view.index = 0; // the oldest frame, as the headless shot always showed
        int age = scrub_pick_shot_age();
        if (scrub_pick_headless_wanted() && age < 0) age = 0;
        if (age >= 0) view.index = std::max(0, frame_history_count() - 1 - age);
        return SUCCEEDED(hr);
    }
};
}

static void overlay(void *window, void (*event)(const void *), const char *shot, bool online, SDL_Event &closing)
{
    SDL_Window *win = static_cast<SDL_Window *>(window);
    if (!g_gfx.dev || (!shot && (!win || !g_gfx.swap)) || ImGui::GetCurrentContext()) return;
    Scrub s; // `online` here is the Online screen, which needs no history
    if (!online && (!frame_history_count() || !s.init(shot != nullptr))) {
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
    } else scrub_view::style();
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
            if (!online && (step == 1 || step == 2)) io.AddMousePosEvent(s.view.button.x, s.view.button.y);
            if (!online && (step == 2 || step == 3)) io.AddMouseButtonEvent(0, step == 2);
        }
        ImGui::NewFrame();
        if (online) s.open = np_ui_draw(shot != nullptr) != 0;
        else s.open = s.view.draw(rewind_online() != 0);
        ImGui::Render();
        ID3D11RenderTargetView *rtv = shot ? s.offscreen : gfx_back_rtv();
        if (!rtv) break;
        g_gfx.ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (shot) {
            if (step == 4) {
                level_ed::shot(rtv, shot);
                if (!online) port_log("scrub: %d frames%s, %s\n", frame_history_count(), rewind_online() ? ", online read only" : "", s.view.result);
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

// A preview asked for from Pause ran the game to a safe point first: it goes back to Pause.
extern "C" void rewind_repause(void)
{
    if (!host_headless() && !host::manual_pause()) host::toggle_pause();
}

extern "C" void rewind_ui(void *window, void (*event)(const void *), const char *shot)
{
    SDL_Event closing{};
    frame_diag_flush();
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
        ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual);
        input_kbm_menu_open(1);
    }
    ImGui::SetCurrentContext(status);
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    input_imgui_pad();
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
