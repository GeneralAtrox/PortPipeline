// SPDX-License-Identifier: GPL-2.0-or-later
// Compile only the existing host font and compositing code. The opening scene,
// its clock and the replay's generated sprite stream are deliberately absent.
#include "../../../Legacy/NativePort/Source/RenderD3D11/OpeningNarrationOverlay.cpp"
#include "../../../Legacy/NativePort/Source/RenderD3D11/OpeningNarrationOverlayText.cpp"
#include "renderer.h"

#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "d2d1.lib")

namespace {
using Microsoft::WRL::ComPtr;
struct Renderer {
    ComPtr<ID3D11DeviceContext> deferred;
    soal::render_d3d11::OpeningNarrationOverlay text;
    unsigned width = 0, height = 0;

    bool record(ID3D11RenderTargetView *view, const unsigned r[4], const float *alpha,
                ID3D11CommandList **commands)
    {
        ComPtr<ID3D11Resource> resource;
        ComPtr<ID3D11Texture2D> target;
        view->GetResource(&resource);
        if (FAILED(resource.As(&target))) return false;
        std::array<float, 4> box;
        std::transform(r, r + 4, box.begin(), [](unsigned n) { return static_cast<float>(n); });
        soal::render_d3d11::OpeningNarrationRowAlpha rows;
        std::copy_n(alpha, rows.size(), rows.begin());
        return text.Render(target.Get(), box, rows) &&
               SUCCEEDED(deferred->FinishCommandList(FALSE, commands));
    }
};
}

void *narration_create(ID3D11Device *device) try
{
    auto renderer = std::make_unique<Renderer>();
    if (!device || FAILED(device->CreateDeferredContext(0, &renderer->deferred)) ||
        !renderer->text.Initialize(device, renderer->deferred.Get())) return nullptr;
    return renderer.release();
}
catch (...) { return nullptr; }

void narration_destroy(void *renderer) { delete static_cast<Renderer *>(renderer); }

// Force font rasterization before accepting a skip. Discard the warm-up draw
// without touching the immediate GX context, including during live resizing.
int narration_prepare(void *renderer, ID3D11RenderTargetView *view, const unsigned rect[4]) try
{
    auto &state = *static_cast<Renderer *>(renderer);
    if (!view || !rect[2] || !rect[3]) return 0;
    if (state.width == rect[2] && state.height == rect[3]) return 1;
    ComPtr<ID3D11CommandList> warmup;
    constexpr float first[5] = {1};
    if (!state.record(view, rect, first, &warmup)) return 0;
    state.width = rect[2];
    state.height = rect[3];
    return 1;
}
catch (...) { return 0; }

int narration_render(void *renderer, ID3D11DeviceContext *context, ID3D11RenderTargetView *view,
                     const unsigned rect[4], const float alpha[5]) try
{
    ComPtr<ID3D11CommandList> commands;
    if (!view || !static_cast<Renderer *>(renderer)->record(view, rect, alpha, &commands)) return 0;
    context->ExecuteCommandList(commands.Get(), TRUE);
    return 1;
}
catch (...) { return 0; }
