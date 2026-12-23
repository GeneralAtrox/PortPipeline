/* Present the aspect-fitted frame with borders. For --ssaa K, resolve
 * mip log2(K) of the larger draw target into the frame before copying. */
#include <string.h>
#include "present.h"
#include "wide_check.h"
#include "netplay_ui.h"
#include "console.h"
#include "host.h"
#include "work_count.h"
#include "base.h"
#include "show_count.h"
#include "frame_diag.h"
#include "play_hitch.h"
#include "rewind.h"
#include "audio_stems.h"
#include "renderdoc_cap.h"
static ID3D11RenderTargetView *g_back_rtv;
ID3D11RenderTargetView *gfx_back_rtv(void) { present_defer_sync(); return g_back_rtv; }
static u32 g_border = 0xff000000u;
void gfx_set_border(u32 argb) { g_border = argb; }
u32 gfx_border(void) { return g_border; }
static ID3D11Texture2D *g_peek; /* gfx_capture_rgb's staging copy, the frame's size */
static void release_frame(void)
{
    if (g_peek) ID3D11Texture2D_Release(g_peek);
    g_peek = NULL;
    if (g_gfx.draw != g_gfx.frame) {
        if (g_gfx.draw_srv) ID3D11ShaderResourceView_Release(g_gfx.draw_srv);
        if (g_gfx.draw_rtv) ID3D11RenderTargetView_Release(g_gfx.draw_rtv);
        if (g_gfx.draw) ID3D11Texture2D_Release(g_gfx.draw);
    }
    g_gfx.draw_srv = NULL;
    g_gfx.draw_rtv = NULL;
    g_gfx.draw = NULL;
    if (g_gfx.frame_rtv) ID3D11RenderTargetView_Release(g_gfx.frame_rtv);
    if (g_gfx.frame) ID3D11Texture2D_Release(g_gfx.frame);
    if (g_back_rtv) ID3D11RenderTargetView_Release(g_back_rtv);
    g_gfx.frame_rtv = NULL;
    g_gfx.frame = NULL;
    g_back_rtv = NULL;
}

static int create_back_rtv(void)
{
    ID3D11Texture2D *back = NULL;
    HRESULT hr = IDXGISwapChain1_GetBuffer(g_gfx.swap, 0, &IID_ID3D11Texture2D, (void **)&back);
    if (SUCCEEDED(hr)) {
        hr = ID3D11Device_CreateRenderTargetView(g_gfx.dev, (ID3D11Resource *)back, NULL, &g_back_rtv);
        ID3D11Texture2D_Release(back);
    }
    if (FAILED(hr)) port_log("gfx: no back buffer view (%08lx)\n", (unsigned long)hr);
    return SUCCEEDED(hr);
}

static u32 ssaa_mip(void) { return g_gfx.ssaa == 4u ? 2u : g_gfx.ssaa == 2u ? 1u : 0u; }

static int create_draw(void)
{
    D3D11_TEXTURE2D_DESC d;
    HRESULT hr;
    g_gfx.draw_w = g_gfx.frame_w << ssaa_mip();
    g_gfx.draw_h = g_gfx.frame_h << ssaa_mip();
    if (!ssaa_mip()) {
        g_gfx.draw = g_gfx.frame;
        g_gfx.draw_rtv = g_gfx.frame_rtv;
        return 1;
    }
    ID3D11Texture2D_GetDesc(g_gfx.frame, &d);
    d.Width = g_gfx.draw_w;
    d.Height = g_gfx.draw_h;
    d.MipLevels = ssaa_mip() + 1u;
    d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    hr = ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_gfx.draw);
    if (SUCCEEDED(hr))
        hr = ID3D11Device_CreateRenderTargetView(g_gfx.dev, (ID3D11Resource *)g_gfx.draw, NULL, &g_gfx.draw_rtv);
    if (SUCCEEDED(hr))
        hr = ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)g_gfx.draw, NULL, &g_gfx.draw_srv);
    if (FAILED(hr)) {
        port_log("gfx: no %ux%u supersampled target (%08lx)\n", g_gfx.draw_w, g_gfx.draw_h, (unsigned long)hr);
        return 0;
    }
    return 1;
}

void gfx_resolve(void)
{
    if (!g_gfx.draw_srv) return;
    ID3D11DeviceContext_GenerateMips(g_gfx.ctx, g_gfx.draw_srv);
    ID3D11DeviceContext_CopySubresourceRegion(g_gfx.ctx, (ID3D11Resource *)g_gfx.frame, 0, 0, 0, 0,
                                              (ID3D11Resource *)g_gfx.draw, ssaa_mip(), NULL);
}

void gfx_present_resume(void);
int gfx_resize(unsigned out_w, unsigned out_h)
{
    D3D11_TEXTURE2D_DESC d;
    GfxFrameShape sh;
    HRESULT hr;
    g_gfx.client_w = out_w, g_gfx.client_h = out_h;
    gfx_output_shape(&g_gfx, &out_w, &out_h, gfx_aspect(), &sh);
    present_defer_sync(), release_frame(), present_defer_drop(); /* present_defer.c: the back buffers are new */
    if (g_gfx.swap) {
        hr = IDXGISwapChain1_ResizeBuffers(g_gfx.swap, 0, out_w, out_h, DXGI_FORMAT_UNKNOWN, g_gfx.swap_flags);
        if (FAILED(hr)) {
            port_log("gfx: ResizeBuffers %ux%u failed (%08lx)\n", out_w, out_h, (unsigned long)hr);
            return 0;
        }
        if (!create_back_rtv()) return 0;
        gfx_present_resume();
    }
    g_gfx.out_w = out_w, g_gfx.out_h = out_h;
    g_gfx.frame_w = sh.w;
    g_gfx.frame_h = sh.h;
    g_gfx.frame_x = sh.x;
    g_gfx.frame_y = sh.y;
    g_gfx.wide_k = sh.wide_k;
    g_gfx.tall_k = sh.tall_k;
    memset(&d, 0, sizeof d);
    d.Width = g_gfx.frame_w;
    d.Height = g_gfx.frame_h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    hr = ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_gfx.frame);
    if (SUCCEEDED(hr))
        hr = ID3D11Device_CreateRenderTargetView(g_gfx.dev, (ID3D11Resource *)g_gfx.frame, NULL, &g_gfx.frame_rtv);
    if (FAILED(hr)) {
        port_log("gfx: no %ux%u frame target (%08lx)\n", g_gfx.frame_w, g_gfx.frame_h, (unsigned long)hr);
        return 0;
    }
    return create_draw();
}

/* The frame sampled to w x h top-down RGB8 in memory, no file: --step-ipc shot_rgb on every console drawing into it. */
int gfx_capture_rgb(u8 *rgb, u32 w, u32 h)
{
    D3D11_TEXTURE2D_DESC d;
    D3D11_MAPPED_SUBRESOURCE m = {0};
    int ok = 0;
    if (!g_gfx.frame || !g_gfx.frame_w || !g_gfx.frame_h) return 0;
    gfx_lock();
    ID3D11Texture2D_GetDesc(g_gfx.frame, &d);
    d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (g_peek || SUCCEEDED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_peek))) {
        ID3D11DeviceContext_CopyResource(g_gfx.ctx, (ID3D11Resource *)g_peek, (ID3D11Resource *)g_gfx.frame);
        ok = SUCCEEDED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)g_peek, 0, D3D11_MAP_READ, 0, &m));
    }
    if (ok) {
        for (u32 y = 0; y < h; y++) {
            const u8 *row = (const u8 *)m.pData + (size_t)(y * g_gfx.frame_h / h) * m.RowPitch;
            for (u32 x = 0; x < w; x++, rgb += 3) memcpy(rgb, row + 4u * (x * g_gfx.frame_w / w), 3);
        }
        ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)g_peek, 0);
    }
    gfx_unlock();
    return ok;
}

static void argb_to_float(u32 argb, float out[4])
{
    out[0] = (float)((argb >> 16) & 0xffu) / 255.0f;
    out[1] = (float)((argb >> 8) & 0xffu) / 255.0f;
    out[2] = (float)(argb & 0xffu) / 255.0f;
    out[3] = (float)(argb >> 24) / 255.0f;
}

void gfx_clear(u32 argb)
{
    float c[4];
    if (!g_gfx.frame_rtv) return;
    argb_to_float(argb | 0xff000000u, c);
    gfx_lock();
    ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, g_gfx.frame_rtv, c);
    gfx_unlock();
}

/* The latency object counts frames the swap chain can take; one taken here is kept for the next gfx_show. Two threads
 * ask (the tick's and the one that shows frames), so the counts held are kept in show_count.c, where none can be lost. */
int gfx_can_show(void) { return show_count_take(g_gfx.latency, 0); }

/* --present-thread: waits a moment for the display to take a frame, holding no lock. */
void gfx_show_wait(void) { u64 b = perf_timer_begin(); show_count_take(g_gfx.latency, 2), perf_timer_end(PERF_T_SHOW_WAIT, b); }

/* One forced Present per second recovers a lost latency count (show_count.c). */
static LONGLONG g_present_at;
static int show_overdue(void)
{
    static u32 times;
    LARGE_INTEGER now, f;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&f);
    if (!g_present_at) g_present_at = now.QuadPart;
    if (now.QuadPart - g_present_at < f.QuadPart) return 0;
    if (times++ % 30u == 0u)
        port_log("gfx: nothing presented for %.1f s: the display takes no frame (%ld count(s) held, %u time(s), vblank %u); "
                 "one is presented anyway\n", (double)(now.QuadPart - g_present_at) / (double)f.QuadPart,
                 show_count_held(), times, port_vblank_count());
    return 1;
}

static double g_fps;
static LONGLONG g_rate_start;
static u32 g_rate_frames;
static int g_nowait;          /* gfx_present_nowait */
static unsigned g_would_wait; /* Presents that would have waited, made again with the lock let go */
static unsigned g_fallbacks;  /* pending frames presented the old way after PENDING_MAX_MS, holding gfx_lock */
static LONGLONG g_fallback_held; /* their time in Present (and --present-stall-us), in counter ticks */

double gfx_presented_fps(void) { return g_fps; }

/* QPC keeps measurement independent of the guest's virtual clock. */
static LONGLONG g_present_worst, g_present_last;

/* --present-cost (runtime/frame_cost.c): how long the last Present call took, in microseconds. */
u64 gfx_last_present_us(void)
{
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return (u64)g_present_last * 1000000u / (u64)f.QuadPart;
}
/* runtime/frame_thread.c's 5 s line: that thread's copies into the back buffer and Presents under gfx_lock, ticks */
static LONGLONG g_split_copy, g_split_present;
void gfx_lock_split(u64 *copy, u64 *present) { *copy = (u64)g_split_copy, *present = (u64)g_split_present; }

static void note_presented(LARGE_INTEGER now, LARGE_INTEGER freq)
{
    static LARGE_INTEGER start, last;
    static LONGLONG worst;
    static u32 shown;
    /* The live readout follows the new focus interval. The five-second
     * log and cumulative diagnostics still include every transition. */
    if (!g_rate_start) g_rate_start = now.QuadPart, g_rate_frames = 0;
    else ++g_rate_frames;
    if (now.QuadPart - g_rate_start >= (g_fps ? freq.QuadPart : freq.QuadPart / 4)) {
        g_fps = g_rate_frames * (double)freq.QuadPart / (double)(now.QuadPart - g_rate_start);
        g_rate_start = now.QuadPart, g_rate_frames = 0;
    }
    if (!start.QuadPart) {
        start = last = now;
        return;
    }
    if (now.QuadPart - last.QuadPart > worst) worst = now.QuadPart - last.QuadPart;
    last = now;
    shown++;
    if (now.QuadPart - start.QuadPart < 5 * freq.QuadPart) return;
    double secs = (double)(now.QuadPart - start.QuadPart) / (double)freq.QuadPart;
    port_log("gfx: %.1f frames a second presented over %.1f s, longest gap %.1f ms (%ux%u %s, vsync %s, longest Present %.1f ms, vblank %u)\n",
             shown / secs, secs, (double)worst * 1000.0 / (double)freq.QuadPart, g_gfx.out_w, g_gfx.out_h,
             host_window_state(), g_gfx.vsync ? "on" : "off", (double)g_present_worst * 1000.0 / (double)freq.QuadPart,
             port_vblank_count());
    start = now;
    shown = 0, worst = 0;
    g_present_worst = 0;
    gfx_lock_report(secs), present_cpu_line(secs);
    static unsigned ww0;
    if (g_nowait && g_would_wait != ww0)
        port_log("gfx: %u Present(s) in those %.1f s would have waited for the display; made again with gfx_lock let go\n",
                 g_would_wait - ww0, secs);
    ww0 = g_would_wait;
    static unsigned fb0;
    static LONGLONG fbh0;
    if (g_fallbacks != fb0)
        port_log("gfx: the 250 ms fallback fired %u time(s) in those %.1f s, took %.1f ms in all\n",
                 g_fallbacks - fb0, secs, (double)(g_fallback_held - fbh0) * 1000.0 / (double)freq.QuadPart);
    fb0 = g_fallbacks, fbh0 = g_fallback_held;
}

/* Retry a busy back buffer without holding gfx_lock between tries. Mode
 * 1 applies to vsync, 2 also to unsynced flips. Fall back after 250 ms. */
#define PENDING_MAX_MS 250
static int g_pending, g_occluded;
static LONGLONG g_pending_at;
void gfx_present_nowait(int on) { g_nowait = on; }
int gfx_present_pending(void) { return g_pending; }

/* Discard the old back-buffer retry, keeping its unused latency count.
 * A focus gap must not make the first fresh flip a blocking fallback. */
void gfx_present_resume(void)
{
    gfx_lock();
    present_defer_sync(), present_defer_drop(), g_pending = g_occluded = 0;
    g_present_at = g_pending_at = g_rate_start = 0;
    g_fps = 0;
    gfx_unlock();
}

int gfx_present_made(void)
{
    LARGE_INTEGER before, after, f;
    int test = g_occluded;
    int nowait, fallback;
    UINT flags = !g_gfx.vsync && g_gfx.tearing ? DXGI_PRESENT_ALLOW_TEARING : 0u;
    HRESULT hr;
    QueryPerformanceCounter(&before);
    QueryPerformanceFrequency(&f);
    if (!g_pending) g_pending_at = before.QuadPart;
    nowait = g_nowait && (g_gfx.vsync || g_nowait > 1) && !test && before.QuadPart - g_pending_at < f.QuadPart * PENDING_MAX_MS / 1000;
    fallback = g_pending && g_nowait && (g_gfx.vsync || g_nowait > 1) && !test && !nowait; /* logged only (note_presented) */
    /* A fast frame never waits on a refresh. Keep the player's VSync setting for release. */
    if (gfx_present_stall_us() && !test && !nowait) pace_sleep_us(gfx_present_stall_us()); /* --present-stall-us */
    if (nowait && (before.QuadPart - g_pending_at) * 1000000 < (LONGLONG)gfx_present_stall_us() * f.QuadPart)
        hr = DXGI_ERROR_WAS_STILL_DRAWING;
    else
        hr = IDXGISwapChain1_Present(g_gfx.swap, !test && g_gfx.vsync && port_speed_rate() == 1u ? 1u : 0u,
                                     test ? DXGI_PRESENT_TEST : flags | (nowait ? DXGI_PRESENT_DO_NOT_WAIT : 0u));
    if (hr == DXGI_ERROR_INVALID_CALL && nowait && !g_gfx.vsync) /* a driver that refuses it unsynced: the old way from now on */
        port_log("gfx: a Present that does not wait was refused with vsync off; it waits from now on\n"), g_nowait = 1,
        hr = IDXGISwapChain1_Present(g_gfx.swap, 0u, flags);
    QueryPerformanceCounter(&after), perf_timer_since(PERF_T_PRESENT, (u64)before.QuadPart); /* base/perf.c, when on */
    if (gfx_on_present_thread()) g_split_present += after.QuadPart - before.QuadPart;
    else hitch_add(HT_PRESENT, (u64)(after.QuadPart - before.QuadPart));
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) { /* nothing queued, no count used: tried again with gfx_lock let go */
        if (!g_pending) g_would_wait++;
        g_pending = 1;
        return 0;
    }
    g_pending = 0;
    if (fallback) g_fallbacks++, g_fallback_held += after.QuadPart - before.QuadPart;
    g_present_last = after.QuadPart - before.QuadPart;
    if (g_present_last > g_present_worst) g_present_worst = g_present_last;
    if (FAILED(hr)) port_exit("the display device was lost", 4);
    if ((hr == DXGI_STATUS_OCCLUDED) != g_occluded) {
        g_occluded = hr == DXGI_STATUS_OCCLUDED;
        port_log("gfx: the window is %s\n", g_occluded ? "hidden: frames are not presented" : "visible again");
    }
    if (test || g_occluded) return 0; /* no queued frame, keep the latency count */
    show_count_used(g_gfx.latency), gfx_note_shown();
    g_present_at = after.QuadPart;
    note_presented(after, f);
    host_window_frame();
    return 1;
}
/* --present-thread's thread, holding no lock: the frame whose Present would have waited, again. 1 if it still waits. */
int gfx_present_retry(void)
{
    if (!g_pending) return 0;
    gfx_lock();
    if (g_pending && g_gfx.swap) present_defer_flip();
    gfx_unlock();
    return g_pending;
}
void rewind_live_paused(void)
{
    if (gfx_back_rtv() && gfx_can_show()) rewind_live_present(), gfx_present_made();
}
static void show_inner(void)
{
    float border[4];
    ID3D11Resource *back = NULL;
    LARGE_INTEGER c0, c1; /* gfx_lock_split */
    work_add(WC_PRESENTS, 1);
    if (!g_gfx.dev) return;
    if (g_gfx.swap && (audio_stem_preview() >= 0 || port_speed_skip_present())) {
        if (!gfx_on_present_thread()) gfx_pump();
        return;
    }
    if (!g_gfx.swap || !g_back_rtv || (!gfx_can_show() && !show_overdue())) {
        if (g_gfx.swap && g_back_rtv && g_gfx.dropped++ % 600u == 0u)
            port_log("gfx: %u frame(s) dropped: the display is not taking them (vblank %u)\n", g_gfx.dropped,
                     port_vblank_count());
        if (!gfx_on_present_thread()) gfx_pump();
        return;
    }
    argb_to_float(g_border | 0xff000000u, border), QueryPerformanceCounter(&c0);
    ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, g_back_rtv, border);
    ID3D11RenderTargetView_GetResource(g_back_rtv, &back);
    ID3D11DeviceContext_CopySubresourceRegion(g_gfx.ctx, back, 0, g_gfx.frame_x, g_gfx.frame_y, 0,
                                              (ID3D11Resource *)g_gfx.frame, 0, NULL);
    console_present_over(back);
    np_ui_present();
    rewind_live_present();
    ID3D11Resource_Release(back);
    if (QueryPerformanceCounter(&c1) && gfx_on_present_thread()) g_split_copy += c1.QuadPart - c0.QuadPart;
    if (!present_defer(gfx_on_present_thread())) gfx_present_made();
    if (!gfx_on_present_thread()) gfx_pump();
}
void present_show(void) { if (g_wide_check) wide_check_present(); show_inner(); rdc_frame_end(); }
void gfx_shutdown(void)
{
    gfx_lock(); /* kept to the end of the process: the thread that shows in-between frames draws no more */
    present_defer_sync(), rewind_live_close();
    np_ui_shutdown();
    if (g_gfx.dropped) port_log("gfx: %u frame(s) dropped in all\n", g_gfx.dropped);
    unsigned n;
    unsigned long long us;
    gfx_lock_waits(&n, &us);
    if (n) port_log("gfx: the game's thread waited %u time(s) for the device context in all, %.1f ms\n", n, (double)us / 1000.0);
    if (g_gfx.latency) CloseHandle(g_gfx.latency);
    g_gfx.latency = NULL;
    release_frame();
    console_present_release();
    frame_gpu_release(), gfx_edges_release();
    if (g_gfx.swap) IDXGISwapChain1_Release(g_gfx.swap);
    if (g_gfx.ctx) ID3D11DeviceContext_Release(g_gfx.ctx);
    if (g_gfx.dev) ID3D11Device_Release(g_gfx.dev);
    g_gfx.swap = NULL, g_gfx.ctx = NULL, g_gfx.dev = NULL;
}
