// The one Scrub screen. The paused overlay (rewind_ui.cpp) and the online one
// (rewind_live.cpp) both draw it, so layout, colours and type cannot differ:
// picture above, the history bar and its controls anchored at the bottom.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include "third_party/imgui/imgui.h"

namespace scrub_view {
struct View {
    ID3D11Texture2D *tex = nullptr;
    ID3D11ShaderResourceView *image = nullptr;
    int index = 0, uploaded = -1, oldest = -1; // oldest: the earliest frame play can resume from
    float panel = 0;                           // the bottom panel's height, as last drawn
    ImVec2 button;                             // Dump this frame, for the headless click
    const char *result = "";

    bool create(); // needs a current history; selects the newest frame
    void release();
    // Read only while online: no Resume, nothing written to the game. false: close.
    bool draw(bool online);
};
void style(); // once, on a new ImGui context
}
