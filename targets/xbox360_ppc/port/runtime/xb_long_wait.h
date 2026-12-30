/* xb_imports.c, after xb_imports_sync.h: a built-in check on guest waits. Every guest kernel wait goes through guest_wait, which times the
 * body (guest_wait_body) on the real clock. A wait that lasts more than 2 s (XB_LONG_WAIT=<ms> changes the limit, 0 turns the check off)
 * is logged when it ends: how long, the host object's kind (Event, Semaphore, Timer, Thread, Mutant ...), the guest token and the guest
 * callers that made it, an armed timer's period, the timeout asked for, how it ended, and the waiting guest thread with its callers. A console
 * game rarely holds a thread that long on purpose, and nothing else in the log names such a wait: Kameo's intro froze 14-37 s on one.
 * At most 64 lines a run. Check runs (XB_SERIAL, XB_CHECK_CLOCK) are not timed: their waits are turns, not real time.
 * Nearest existing: XB_WAIT_STATS and XB_WAIT_TRACE (xb_wait_stats.h, xb_timeline.h) - both off by default, and they name a host object
 * only by its host handle value, never its kind, its token or who made it. */
#pragma once
static HANDLE thread_done_of(HANDLE h);   /* xb_imports_thread.h: a guest thread's handle waits on its "done" event */

static int thread_done_on(void)   /* XB_THREAD_DONE=0: a wait on a guest thread waits for the host thread's teardown, as before 2026-12-20 */
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_THREAD_DONE"); on = !(e && e[0] == '0'); }
    return on;
}

static LONG64 lw_limit(void)   /* the limit in counter ticks, 0 off */
{
    static LONG64 lim = -1;
    if (lim < 0) {
        const char *e = getenv("XB_LONG_WAIT");
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        lim = (e && *e ? _atoi64(e) : 2000) * f.QuadPart / 1000;
    }
    return lim;
}

typedef struct { unsigned short len, max; unsigned short *text; } LwName;   /* the UNICODE_STRING that heads OBJECT_TYPE_INFORMATION */
typedef LONG (WINAPI *LwQuery)(HANDLE, int, void *, ULONG, ULONG *);

static void lw_kind(HANDLE h, char *out, size_t size)
{
    static LwQuery query;
    __declspec(align(8)) unsigned char buf[512];
    ULONG len = 0;
    int i;
    sprintf_s(out, size, "?");
    if (!query) query = (LwQuery)(void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryObject");
    if (!h || !query || query(h, 2 /* ObjectTypeInformation */, buf, sizeof buf, &len) < 0) return;
    {
        const LwName *n = (const LwName *)buf;
        for (i = 0; i < n->len / 2 && i < (int)size - 1; i++) out[i] = (char)n->text[i];
        out[i] = 0;
    }
}

static void lw_report(double secs, DWORD n, const HANDLE *objects, DWORD ms, DWORD got)
{
    static volatile LONG lines;
    char kind[64], tmo[32];
    u32 token = 0, up0 = 0, up1 = 0, i;
    LONG period = 0;
    s64 next = 0;
    if (InterlockedIncrement(&lines) > 64) return;
    lw_kind(n ? objects[0] : NULL, kind, sizeof kind);
    AcquireSRWLockShared(&s_handle_lock);
    for (i = 0; n && i < (u32)s_handle_n && i < HANDLE_MAX; i++)
        if (s_handles[i] == objects[0]) {
            token = HANDLE_BASE + 4u * i, up0 = s_handle_by[i].up[0], up1 = s_handle_by[i].up[1];
            next = s_timer[i].next, period = s_timer[i].period;
            break;
        }
    ReleaseSRWLockShared(&s_handle_lock);
    if (ms == INFINITE) sprintf_s(tmo, sizeof tmo, "none");
    else sprintf_s(tmo, sizeof tmo, "%lu ms", ms);
    port_log("long wait: %.2f s, %s on %lu object(s), the first a %s (host %p, %s%08x made under %08x %08x; timer period %ld ms%s), "
             "timeout %s, ended %s; guest thread %08x (host %lu) from %08x %08x %08x %08x, frame %u\n",
             secs, n ? "a wait" : "a delay", n, kind, n ? objects[0] : NULL, token ? "token " : "in-place object, no token ", token, up0, up1,
             (long)period, next ? ", armed relative" : "", tmo, got == WAIT_TIMEOUT ? "by the timeout" : got == WAIT_FAILED ? "failed" : "signalled",
             ws_me(), GetCurrentThreadId(), xb_caller(0), xb_caller(1), xb_caller(2), xb_caller(3), xb_frame_number());
}

static __declspec(thread) LONG64 t_pacer_waited;   /* its guest waits since the last Swap, in counter ticks */

static void wait_elapsed(LARGE_INTEGER a, LONG64 lim, DWORD n, const HANDLE *asked, DWORD ms, DWORD got)
{
    LARGE_INTEGER b, f;
    QueryPerformanceCounter(&b);
    if (t_pacer) t_pacer_waited += b.QuadPart - a.QuadPart;
    if (lim && b.QuadPart - a.QuadPart > lim) {
        QueryPerformanceFrequency(&f);
        lw_report((double)(b.QuadPart - a.QuadPart) / (double)f.QuadPart, n, asked, ms, got);
    }
}

static DWORD guest_wait(HANDLE signal, DWORD n, const HANDLE *objects, BOOL all, DWORD ms)
{
    LARGE_INTEGER a;
    LONG64 lim = s_check ? 0 : lw_limit();
    DWORD got, i;
    HANDLE done[64];
    const HANDLE *asked = objects;   /* the report names what the game waited on */
    if (!s_check && n && n <= 64 && thread_done_on()) {
        for (i = 0; i < n; i++) done[i] = thread_done_of(objects[i]);
        objects = done;
    }
    if (!lim && !t_pacer) return guest_wait_body(signal, n, objects, all, ms);
    QueryPerformanceCounter(&a);
    got = guest_wait_body(signal, n, objects, all, ms);
    wait_elapsed(a, lim, n, asked, ms, got);
    return got;
}
