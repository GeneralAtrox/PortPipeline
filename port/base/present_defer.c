/* --present-defer on|off (default on): the thread that shows in-between frames (runtime/frame_thread.c) no longer holds
 * gfx_lock while its Present waits.
 *
 * What the game's thread waited on (measured 2026-12-19): that thread drew an in-between frame, copied it into the back
 * buffer and called Present, all under gfx_lock. The Present itself took about 5 ms (Tech Romancer full screen on the
 * user's laptop: 3,841 ms of Present in 5.0 s at 144 a second; Speed Devils headless: 2,322 ms), longest about one
 * refresh, with no DXGI_ERROR_WAS_STILL_DRAWING ever returned: the driver blocks in Present until the GPU has finished
 * the frame, which waits on the display releasing the back buffer. The game's thread, wanting the device context for
 * its render or its frame's end, waited behind it: 1,898.8 ms in 5.0 s (Tech Romancer), 788-1,015 ms (Speed Devils).
 *
 * With this on, the frame's commands end with a GPU signal (a fence, or an event query where the driver has none) and
 * are flushed; the lock is let go, the thread waits for the signal holding nothing, then takes the lock again for a
 * Present that has nothing left to wait for. If the game's thread shows a frame of its own in between, that frame
 * replaces the deferred one (the back buffer is overwritten under the lock) and the deferred Present is dropped: the
 * latency count it held is the one the game's frame uses. Nothing the game sees changes: no game state, no frame
 * target, no read-back depends on when the back buffer is presented. --present-defer off is the old path exactly. */
#include <string.h>
#include <windows.h>
#define COBJMACROS
#pragma warning(push)
#pragma warning(disable : 4201) /* the SDK's nameless unions, as in present.h */
#include <d3d11_4.h>
#pragma warning(pop)
#include "present.h"
#include "host.h"
#include "base.h"
#include "play_stats.h"

static int g_off;               /* --present-defer off */
static int g_armed;             /* the thread of in-between frames asked for it (present_defer_arm) */
static volatile LONG g_due;     /* a frame is in the back buffer; its Present is deferred */
static ID3D11Fence *g_fence;    /* the GPU's signal: ID3D11DeviceContext4::Signal ... */
static ID3D11DeviceContext4 *g_ctx4;
static HANDLE g_event;
static UINT64 g_value;
static ID3D11Query *g_query;    /* ... or an event query, polled, where there is no fence */
static int g_tried;
static volatile LONG g_cpu, g_flipping;
static void (*g_cpu_shown)(void);
void present_defer_cpu(void (*shown)(void))
{
    g_cpu_shown = shown;
    InterlockedExchange(&g_cpu, g_armed);
}

/* With a single producer of back buffers, the CPU presenter can give up
 * the context for the flip itself too. Resize, overlays and shutdown take
 * gfx_lock first, then wait only for the swap chain. Answer DXGI's sent
 * messages as in host_gfx_lock.cpp. The flip releases its claim BEFORE
 * retaking gfx_lock, so the window can enter a modal loop immediately. */
void present_defer_sync(void)
{
    if (!g_cpu || gfx_on_present_thread()) return;
    while (InterlockedCompareExchange(&g_flipping, 0, 0)) {
        MSG m;
        PeekMessageW(&m, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        SwitchToThread();
    }
    present_defer_drop();
}

/* host_gfx_lock.cpp: a flip is in flight, holding no lock. The device context is still in use by it (an immediate
 * context takes one thread at a time), so a take of gfx_lock by any other thread waits for it to end. */
int present_defer_flipping(void) { return InterlockedCompareExchange(&g_flipping, 0, 0) != 0; }

void present_defer_flip(void)
{
    if (!g_cpu || !gfx_on_present_thread()) {
        gfx_present_made();
        return;
    }
    InterlockedExchange(&g_flipping, 1);
    gfx_unlock();
    if (gfx_present_made()) g_cpu_shown();
    InterlockedExchange(&g_flipping, 0);
    gfx_lock();
}
static u64 g_wait_ticks, g_present_ticks, g_waits, g_dropped, g_timeouts; /* this thread's 5 s line (present_defer_line) */

/* The swap chain's buffers: with a third, a Present never waits for the buffer on screen to be let go (off: today's 2). */
int present_defer_buffers(void) { return g_off ? 2 : 3; }

int present_defer_option(const char *arg, const char *value)
{
    if (strcmp(arg, "--present-defer") || !value) return 0;
    g_off = !strcmp(value, "off");
    return 2;
}

void present_defer_arm(void) { g_armed = !g_off; }

static void make_signal(void)
{
    ID3D11Device5 *dev5 = NULL;
    D3D11_QUERY_DESC q = {D3D11_QUERY_EVENT, 0};
    g_tried = 1;
    if (SUCCEEDED(ID3D11Device_QueryInterface(g_gfx.dev, &IID_ID3D11Device5, (void **)&dev5)) &&
        SUCCEEDED(ID3D11DeviceContext_QueryInterface(g_gfx.ctx, &IID_ID3D11DeviceContext4, (void **)&g_ctx4)) &&
        SUCCEEDED(ID3D11Device5_CreateFence(dev5, 0, D3D11_FENCE_FLAG_NONE, &IID_ID3D11Fence, (void **)&g_fence)) &&
        (g_event = CreateEventW(NULL, FALSE, FALSE, NULL)) != NULL) {
        ID3D11Device5_Release(dev5);
        port_log("gfx: in-between frames' Present waits for the GPU holding no lock (a fence; --present-defer off: the old way)\n");
        return;
    }
    if (dev5) ID3D11Device5_Release(dev5);
    if (g_ctx4) ID3D11DeviceContext4_Release(g_ctx4);
    if (g_fence) ID3D11Fence_Release(g_fence);
    g_ctx4 = NULL, g_fence = NULL;
    if (FAILED(ID3D11Device_CreateQuery(g_gfx.dev, &q, &g_query))) g_query = NULL;
    port_log("gfx: in-between frames' Present waits for the GPU holding no lock (%s)\n",
             g_query ? "an event query, polled" : "no signal: it waits as before");
}

/* show_inner, holding gfx_lock, the frame copied into the back buffer: 1 if its Present is deferred (the caller makes
 * none now). On the game's thread, a deferred frame of the other thread's is replaced by this one: 0, Present now. */
int present_defer(int on_present_thread)
{
    if (!on_present_thread || !g_armed) {
        if (g_due) g_due = 0, g_dropped++;
        return 0;
    }
    if (!g_tried) make_signal();
    if (g_fence) {
        ID3D11DeviceContext4_Signal(g_ctx4, g_fence, ++g_value);
        ID3D11Fence_SetEventOnCompletion(g_fence, g_value, g_event);
    } else if (g_query) {
        ID3D11DeviceContext_End(g_gfx.ctx, (ID3D11Asynchronous *)g_query);
    } else if (!g_cpu) {
        return 0;
    }
    ID3D11DeviceContext_Flush(g_gfx.ctx);
    g_due = 1;
    return 1;
}

int present_defer_due(void) { return g_due; }

/* present.c's gfx_resize, holding gfx_lock: the back buffers are new, so a deferred frame is gone */
void present_defer_drop(void)
{
    if (g_due) g_due = 0, g_dropped++;
}

static u64 qpc(void)
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (u64)t.QuadPart;
}

/* The query's state, holding gfx_lock for one look: 1 done */
static int query_done(void)
{
    int done;
    if (gfx_lock_wanted()) return 0; /* the game's thread first */
    gfx_lock();
    done = !g_due || ID3D11DeviceContext_GetData(g_gfx.ctx, (ID3D11Asynchronous *)g_query, NULL, 0,
                                                 D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK;
    gfx_unlock();
    return done;
}

#define DEFER_MAX_MS 100u /* a GPU that never signals (a lost device): presented anyway after this */

/* The thread of in-between frames, holding no lock: the deferred frame's Present once the GPU has finished it. */
void present_defer_finish(void)
{
    u64 t0, t1, t2;
    if (!g_due) return;
    t0 = qpc();
    if (g_fence) {
        if (WaitForSingleObject(g_event, DEFER_MAX_MS) != WAIT_OBJECT_0) g_timeouts++;
    } else if (g_query) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        while (!query_done()) {
            if ((qpc() - t0) * 1000u > (u64)f.QuadPart * DEFER_MAX_MS) {
                g_timeouts++;
                break;
            }
            pace_sleep_us(200u);
        }
    }
    t1 = qpc();
    gfx_lock();
    if (g_due) {
        g_due = 0;
        present_defer_flip();
        if (!g_cpu) play_stats_shown();
    }
    gfx_unlock();
    t2 = qpc();
    g_waits++, g_wait_ticks += t1 - t0, g_present_ticks += t2 - t1;
}

void present_cpu_line(double secs)
{
    static u64 c0, p0;
    u64 c, p;
    LARGE_INTEGER f;
    if (!g_cpu || !gfx_on_present_thread()) return;
    gfx_lock_split(&c, &p);
    QueryPerformanceFrequency(&f);
    port_log("gfx: in those %.1f s, back-buffer copy %.1f ms, Present %.1f ms outside gfx_lock\n", secs,
             (double)(c - c0) * 1000.0 / (double)f.QuadPart, (double)(p - p0) * 1000.0 / (double)f.QuadPart);
    c0 = c, p0 = p;
    present_defer_line(secs);
}

/* frame_thread.c's 5 s line */
void present_defer_line(double secs)
{
    LARGE_INTEGER f;
    if (!g_waits && !g_dropped) return;
    QueryPerformanceFrequency(&f);
    port_log("gfx: in those %.1f s, %llu deferred Present(s): waited for the GPU %.1f ms holding no lock, then "
             "spent %.1f ms presenting; %llu replaced by the game's own frame, %llu signal(s) late\n", secs, g_waits,
             (double)g_wait_ticks * 1000.0 / (double)f.QuadPart, (double)g_present_ticks * 1000.0 / (double)f.QuadPart,
             g_dropped, g_timeouts);
    g_waits = g_dropped = g_timeouts = g_wait_ticks = g_present_ticks = 0;
}
