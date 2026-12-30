// Scrub during online play. The room keeps polling and presenting: the screen
// (rewind_view.cpp) is drawn over the live frame instead of pausing the game,
// and it only reads the thumbnail history.
// Nearest existing: rewind_ui.cpp - it owns the loop and pauses the game.
#if __has_include(<SDL3/SDL.h>)
#include <SDL3/SDL.h>
#include "third_party/imgui/imgui.h"
#include "third_party/imgui/imgui_impl_dx11.h"
#include "third_party/imgui/imgui_impl_sdl3.h"
#include "input_imgui.hpp"
#include "rewind_view.hpp"
#include "present.h"
#include "frame_diag.h"
#include "rewind.h"
#include "netplay_ui.h"
#include "controls.hpp"
#include "host_internal.hpp"
#include "host.h"

namespace {
ImGuiContext *history;
scrub_view::View view;

struct HistoryContext {
    ImGuiContext *previous;
    HistoryContext() {
        gfx_lock();
        previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(history);
    }
    ~HistoryContext() { ImGui::SetCurrentContext(previous); gfx_unlock(); }
};
}

extern "C" void rewind_live_close()
{
    if (!history) return;
    HistoryContext context;
    view.release();
    if (ImGui::GetIO().BackendRendererUserData) ImGui_ImplDX11_Shutdown();
    if (ImGui::GetIO().BackendPlatformUserData) {
        SDL_CaptureMouse(false);
        ImGui_ImplSDL3_Shutdown();
    }
    ImGui::DestroyContext(history);
    history = nullptr;
    frame_history_hold(0);
    input_kbm_menu_open(host::manual_pause() || host::controls_wanted());
    port_log("scrub: online history closed\n");
}

extern "C" void rewind_live_open()
{
    if (history) { rewind_live_close(); return; }
    if (g_gfx.swap) frame_diag_flush(); // open on the newest shown frame
    if (!host::window() || !g_gfx.swap || !frame_history_count()) {
        port_log("scrub: no frame history to show yet\n");
        host_notice("No frame history yet");
        return;
    }
    if (np_ui_wanted() && !np_ui_playing()) {
        port_log("scrub: the Online screen is up; close it first\n");
        return;
    }
    HistoryContext context;
    if (np_ui_wanted()) {
        np_ui_done();
        np_ui_shutdown();
    }
    history = ImGui::CreateContext();
    ImGui::SetCurrentContext(history);
    ImGui::GetIO().IniFilename = nullptr;
    scrub_view::style();
    view = scrub_view::View{};
    if (!ImGui_ImplSDL3_InitForD3D(host::window()) || !ImGui_ImplDX11_Init(g_gfx.dev, g_gfx.ctx) || !view.create()) {
        ImGui::SetCurrentContext(nullptr);
        rewind_live_close();
        port_log("scrub: online history overlay unavailable\n");
        return;
    }
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual);
    controls::release();
    input_kbm_menu_open(1);
    frame_history_hold(1);
    port_log("scrub: online history open, %d frames, read only\n", frame_history_count());
}

extern "C" int rewind_live_event(const void *event)
{
    auto *e = static_cast<const SDL_Event *>(event);
    if (!history) {
        // A live status panel normally consumes keyboard input before hotkeys.
        return e->type == SDL_EVENT_KEY_DOWN && e->key.scancode == SDL_SCANCODE_F6 &&
               np_ui_wanted() && np_ui_playing() && controls::event(*e);
    }
    HistoryContext context;
    ImGui_ImplSDL3_ProcessEvent(e);
    return e->type != SDL_EVENT_QUIT && (e->type < SDL_EVENT_WINDOW_FIRST || e->type > SDL_EVENT_WINDOW_LAST);
}

extern "C" void rewind_live_update()
{
    if (!history) return;
    if (!rewind_online() || view.index >= frame_history_count() || np_ui_wanted() || host::controls_wanted()) {
        rewind_live_close();
        return;
    }
    bool open;
    {
        HistoryContext context;
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        input_imgui_pad();
        ImGui::NewFrame();
        open = view.draw(true);
        ImGui::Render();
    }
    if (!open) rewind_live_close();
    if (host::manual_pause()) {
        // Keep pumping the solo room so a new seat can end Pause immediately.
        gfx_lock();
        if (!open) host::redraw_paused();
        else rewind_live_paused();
        gfx_unlock();
    }
}

extern "C" void rewind_live_present()
{
    if (!history || view.uploaded < 0) return;
    HistoryContext context;
    auto *target = gfx_back_rtv();
    g_gfx.ctx->OMSetRenderTargets(1, &target, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g_gfx.ctx->OMSetRenderTargets(0, nullptr, nullptr);
}
#endif
