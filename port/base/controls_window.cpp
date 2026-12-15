// Like the level editor and frame history, run on the window thread with
// the presentation lock held. Only window events continue to the host.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
#include <SDL3/SDL.h>
#include "third_party/imgui/imgui.h"
#include "third_party/imgui/imgui_impl_dx11.h"
#include "third_party/imgui/imgui_impl_sdl3.h"
#include "host.h"
#include "host_internal.hpp"
#include "controls.hpp"
#include "settings_ui.hpp"
#include "audio_stems.h"
#include "customiser.hpp"
#include "present.h"

namespace host {
namespace {
bool requested;
bool running;
controls::Settings before;
SettingsTab page;

void devices()
{
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    controls::set_device(n && ids ? SDL_GetGamepadNameForID(ids[0]) : nullptr);
    SDL_free(ids);
}

bool run(SDL_Window *win, void (*event)(const void *), SDL_Event &closing)
{
    for (;;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (page == SettingsTab::Inputs && controls::capture(e)) continue;
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_GAMEPAD_ADDED || e.type == SDL_EVENT_GAMEPAD_REMOVED) devices();
            if (e.type == SDL_EVENT_QUIT || (e.type >= SDL_EVENT_WINDOW_FIRST && e.type <= SDL_EVENT_WINDOW_LAST)) {
                if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                    customiser::save();
                    closing = e;
                    break;
                }
                if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST || e.type == SDL_EVENT_WINDOW_MINIMIZED) {
                    audio_hold(AUDIO_OVERLAY, 1);
                    audio_stem_solo(-1);
                }
                event(&e);
            }
        }
        if (closing.type) break;
        if (SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED) {
            SDL_WaitEventTimeout(nullptr, 100);
            continue;
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        bool open = customiser::draw(page);
        audio_hold(AUDIO_OVERLAY, !audio_stem_preview_ready());
        ImGui::Render();
        if (!open) break;
        ID3D11RenderTargetView *rtv = gfx_back_rtv();
        if (!rtv) break;
        g_gfx.ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_gfx.ctx->OMSetRenderTargets(0, nullptr, nullptr);
        if (FAILED(g_gfx.swap->Present(1, 0))) break;
        // Let the game produce the next audio buffer. Its next event pump
        // resumes this same Settings session with inputs still captured.
        if (audio_stem_preview() >= 0) {
            customiser::resume();
            return true;
        }
    }
    return false;
}

} // namespace

void controls_request(SettingsTab tab)
{
    requested = true;
    page = tab;
}
bool controls_wanted() { return requested; }

void controls_run(SDL_Window *win, void (*event)(const void *))
{
    SDL_Event closing{};
    if (!running && win && g_gfx.dev && g_gfx.swap && !ImGui::GetCurrentContext()) {
        input_kbm_menu_open(1);
        mouse_capture_sync();
        ImGui::CreateContext();
        int w = 0, h = 0;
        SDL_GetWindowSize(win, &w, &h);
        controls::init_ui(settings_ui::scale(w, h));
        if (ImGui_ImplSDL3_InitForD3D(win)) {
            if (ImGui_ImplDX11_Init(g_gfx.dev, g_gfx.ctx)) {
                running = true;
                before = controls::snapshot();
                customiser::open();
                devices();
                ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll);
            } else ImGui_ImplSDL3_Shutdown();
        }
        if (!running) {
            ImGui::DestroyContext();
            input_kbm_menu_open(manual_pause());
        }
    }
    if (!running) {
        requested = false;
        return;
    }
    if (win && g_gfx.dev && g_gfx.swap && run(win, event, closing)) return;
    audio_stem_solo(-1);
    controls::save_changes(before);
    ImGui_ImplDX11_Shutdown();
    SDL_CaptureMouse(false); // the click that closed the screen may have left ImGui's capture on (rewind_ui.cpp)
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    running = requested = false;
    input_kbm_menu_open(manual_pause());
    if (closing.type) event(&closing);
    else customiser::resume();
}
} // namespace host
