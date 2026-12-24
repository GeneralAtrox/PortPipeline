// --present-thread's lock around the device context (host.h), split from host_window.cpp at its 400-line cap.
// Nearest existing: host_window.cpp - the window and its events; this lock is shared by both threads and needs none of
// the window's state.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "base.h"
#include "host.h"
#include "frame_diag.h"
#include "play_hitch.h"

// The game's thread is the window's: while it waits it answers messages sent to the window, since a present on the other
// thread can wait for those. It says it is waiting, so the other thread, which draws frame after frame, cannot keep it out.
static CRITICAL_SECTION g_gfx_cs;
static volatile LONG g_gfx_mt, g_gfx_wanted, g_gfx_waits, g_gfx_takes; static volatile LONGLONG g_gfx_wait_us; /* the game's thread's waits and takes (gfx_lock_report) */
static __declspec(thread) int g_gfx_present_thread, g_gfx_depth; /* depth: this thread's takes still held (a nested one waits for nothing) */

extern "C" void gfx_lock_on(void)
{
    InitializeCriticalSection(&g_gfx_cs);
    g_gfx_mt = 1;
}

extern "C" int present_defer_flipping(void); // present_defer.c: the CPU presenter's flip, made with the lock let go

static void answer_sent(void)
{
    MSG m;
    PeekMessageW(&m, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    SwitchToThread();
}

extern "C" void gfx_lock(void)
{
    if (!g_gfx_mt) return;
    if (g_gfx_present_thread || g_gfx_depth++) { /* that thread, or a take inside one this thread holds */
        EnterCriticalSection(&g_gfx_cs);
        return;
    }
    InterlockedIncrement(&g_gfx_takes);
    InterlockedIncrement(&g_gfx_wanted);
    // A flip starts only under the lock, so once it is held no new one can; one already in flight still uses the
    // device context, so wait for it to end (answering sent messages, as for the lock) before using the context.
    int busy = !TryEnterCriticalSection(&g_gfx_cs);
    if (busy || present_defer_flipping()) {
        LARGE_INTEGER a, b, f;
        QueryPerformanceCounter(&a);
        if (busy) do answer_sent(); while (!TryEnterCriticalSection(&g_gfx_cs));
        while (present_defer_flipping()) answer_sent();
        QueryPerformanceCounter(&b);
        QueryPerformanceFrequency(&f);
        hitch_add(HT_GFX_LOCK, (u64)(b.QuadPart - a.QuadPart));
        InterlockedIncrement(&g_gfx_waits);
        InterlockedAdd64(&g_gfx_wait_us, (b.QuadPart - a.QuadPart) * 1000000 / f.QuadPart);
        if ((b.QuadPart - a.QuadPart) * 10 >= f.QuadPart)
            port_log("gfx: the game's thread waited %lld ms for the device context\n", (b.QuadPart - a.QuadPart) * 1000 / f.QuadPart);
    }
    InterlockedDecrement(&g_gfx_wanted);
}

extern "C" int gfx_try_lock(void)
{
    if (!g_gfx_mt) return 1;
    if (!TryEnterCriticalSection(&g_gfx_cs)) return 0;
    if (!g_gfx_present_thread && !g_gfx_depth && present_defer_flipping()) { // the context is still the flip's
        LeaveCriticalSection(&g_gfx_cs);
        return 0;
    }
    if (!g_gfx_present_thread) g_gfx_depth++;
    return 1;
}

extern "C" void gfx_unlock(void)
{
    if (!g_gfx_mt) return;
    if (!g_gfx_present_thread && g_gfx_depth > 0) g_gfx_depth--;
    LeaveCriticalSection(&g_gfx_cs);
}

extern "C" void gfx_lock_present_thread(void) { g_gfx_present_thread = 1; }
extern "C" int gfx_on_present_thread(void) { return g_gfx_present_thread; }
extern "C" int gfx_lock_wanted(void) { return g_gfx_wanted != 0; }
extern "C" void gfx_lock_waits(unsigned *n, unsigned long long *us) { *n = (unsigned)g_gfx_waits, *us = (unsigned long long)g_gfx_wait_us; }

// present.c's 5 s lines: the game's thread's waits for the lock (as before), and its takes of it (a nested take not counted).
extern "C" void gfx_lock_report(double secs)
{
    static unsigned waits0, takes0;
    static unsigned long long us0;
    unsigned n = (unsigned)g_gfx_waits, t = (unsigned)g_gfx_takes;
    unsigned long long us = (unsigned long long)g_gfx_wait_us;
    if (n != waits0)
        port_log("gfx: the game's thread waited %u time(s) for the device context in those %.1f s, %.1f ms in all\n", n - waits0,
                 secs, (double)(us - us0) / 1000.0);
    if (t != takes0) port_log("gfx: the game's thread took the device context %u time(s) in those %.1f s\n", t - takes0, secs);
    waits0 = n, us0 = us, takes0 = t;
}

// A console's picture on the game's thread (gfx_batch(1) .. gfx_batch(0)): its device work, from composing it to posting it,
// under one take of the lock, not one a step, since each take could meet the thread that shows frames. A window pump asked
// for inside (a post's) runs at the end, with the lock let go: a menu held open, which runs the game from inside the
// pump, must never hold it. Only the game's thread calls these.
static int g_batch, g_batch_pump;
extern "C" void gfx_batch(int on)
{
    if (on) {
        gfx_lock();
        g_batch++;
        return;
    }
    int pump = --g_batch == 0 && g_batch_pump;
    if (pump) g_batch_pump = 0;
    gfx_unlock();
    if (pump) gfx_pump();
}
extern "C" int gfx_batch_pump_later(void) { return g_batch ? (g_batch_pump = 1) : 0; }

// Game thread samples the cumulative clock at most once per 100 ms.
extern "C" void gfx_lock_snapshot(LockSnapshot *p)
{
    struct Sample { u64 ms, us; };
    static Sample ring[51];
    static unsigned next, count;
    u64 now = GetTickCount64();
    p->takes = (u32)g_gfx_takes, p->waits = (u32)g_gfx_waits, p->us = (u64)g_gfx_wait_us;
    if (!count || now - ring[(next+50)%51].ms >= 100) {
        ring[next] = {now, p->us};
        next = (next+1)%51;
        if (count < 51) count++;
    }
    while (count > 1 && now - ring[(next+51-count)%51].ms > 5000) count--;
    Sample start = ring[(next+51-count)%51];
    p->pct = now > start.ms ? (double)(p->us-start.us) / (10.0 * (double)(now-start.ms)) : 0;
}
