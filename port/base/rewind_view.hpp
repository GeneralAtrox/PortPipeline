// The one Scrub screen. The paused overlay (rewind_ui.cpp) and the online one
// (rewind_live.cpp) both draw it, so layout, colours and type cannot differ:
// picture above, the history bar and its controls anchored at the bottom.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include "third_party/imgui/imgui.h"
#include "scrub_pick.h"

namespace scrub_view {
struct View {
    ID3D11Texture2D *tex = nullptr;
    ID3D11ShaderResourceView *image = nullptr;
    int index = 0, uploaded = -1, oldest = -1; // oldest: the earliest frame play can resume from
    int exact_index = -1;                      // the sample exact belongs to: moving the bar drops it
    u32 exact = 0, uploaded_vb = 0;            // a frame chosen between two samples, by its vertical blank
    float panel = 0;                           // the bottom panel's height, as last drawn
    ImVec2 button;                             // Dump this frame, for the headless click
    const char *result = "";
    int layer = 0, hover_x = -1, hover_y = -1; // pixel picking (native frame only): the layer under the pointer
    bool idmap = false;                        // P: the draw-id map in place of the frame
    ScrubHitStack hit{};

    void pick(ImVec2 min, ImVec2 size);        // the pointer over the native frame
    void choose(u32 vb);                       // the frame at vb, beside the first sample at or after it
    void step(int dir, u32 vb);                // the frame shown just before or after vb
    void step_buttons(u32 vb);
    void pick_card(int age);                   // what the hovered and locked draws are

    bool create(); // needs a current history; selects the newest frame
    void release();
    // Read only while online: no Resume, nothing written to the game. false: close.
    bool draw(bool online);
};
void style(); // once, on a new ImGui context
}
