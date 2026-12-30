/* What a headless --fixed-clock run is on the Xbox 360: every clock the game can see is the base's virtual time, as xbp_main.c
 * and xbp_thread.c do. Keep the guest's real event, semaphore and mutex
 * operations, including atomic signal-and-wait. A kernel timer is an event
 * signalled by the virtual clock. No Win32 timer supplies guest time here.
 *
 * Until 2026-12-24 this was asked for with XB_CHECK_CLOCK=1, and a plain fixed-clock run mixed two times: the time base and
 * KeTimeStampBundle (GetTickCount) moved only at a Swap, while waits, kernel timers, the audio and the display clock ran on
 * real time. Viva Pinata's loading screen (821c0238) calls Swap only once GetTickCount is 33 ms on, so it never did again.
 * Too Human started its movie player over and over in frame 2 until guest memory ran out, 6 runs in 8.
 * XB_CHECK_CLOCK=0 is that old route, to compare with. A run with a window still takes it: this clock is not proven there. */
#include "present.h"
#include "xb_serial_watch.h"   /* a check run that stands still stops, and says where */

static SRWLOCK s_check_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE s_check_changed = CONDITION_VARIABLE_INIT;

void xb_check_begin(void)
{
    const char *e = getenv("XB_CHECK_CLOCK");
    const char *wait = getenv("XB_WAIT_FAST"), *prio = getenv("XB_THREAD_PRIO");
    s_wait_fast = !host_fixed_clock() && !(wait && wait[0] == '0');
    s_thread_prio = !host_fixed_clock() && !(prio && prio[0] == '0');
    s_check = g_gfx.headless && host_fixed_clock() && !(e && !strcmp(e, "0"));
    if (s_check) {
        t_guest = 1;
        s_running = 1;
        /* Request the existing call safe point throughout a check run. */
        InterlockedIncrement(&xb_suspends);
    }
    if (s_check) port_log("check clock: guest deadlines on base virtual time\n");
    if (s_check) serial_begin(), stall_watch_begin();
}

static s64 check_now(void)
{
    return (s64)*host_virt_ptr();
}

/* Same noon epoch as base/clock.c. Split whole seconds before multiplying. */
static s64 check_filetime(void)
{
    s64 t = check_now();
    return 125912016000000000LL + t / VIRT_HZ * 10000000 + t % VIRT_HZ * 10000000 / VIRT_HZ;
}

static u64 system_filetime(void)
{
    FILETIME ft;
    if (s_check) return (u64)check_filetime();
    GetSystemTimeAsFileTime(&ft);
    return ((u64)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

/* Called with s_handle_lock held. Units in s_timer are FILETIME here. */
static BOOL check_arm(u32 i, HANDLE h, const LARGE_INTEGER *due, LONG period)
{
    if (!due) {
        s_timer[i].next = 0;
        return TRUE;
    }
    s64 now = check_filetime(), date = due->QuadPart;
    if (date < now - INT64_MAX || period < 0 || !ResetEvent(h)) return FALSE;
    s_timer[i].next = date < 0 ? now - date : date;
    s_timer[i].period = period;
    if (date >= 0 && date <= now) {
        s_timer[i].next = period ? now + (s64)period * 10000 : 0;
        return SetEvent(h);
    }
    return TRUE;
}

static void check_timers(void)
{
    AcquireSRWLockExclusive(&s_handle_lock);
    s64 now = check_filetime();
    for (u32 i = 0; i < (u32)s_handle_n; ++i) {
        s64 due = s_timer[i].next, period = (s64)s_timer[i].period * 10000;
        if (!due || now < due) continue;
        s_timer[i].next = period ? now + period - (now - due) % period : 0;
        SetEvent(s_handles[i]);
    }
    ReleaseSRWLockExclusive(&s_handle_lock);
}

void xb_check_tick(void)
{
    if (!s_check) {
        host_virt_to_tick();
        return;
    }
    AcquireSRWLockExclusive(&s_check_lock);
    host_virt_to_tick();
    check_timers();
    WakeAllConditionVariable(&s_check_changed);
    ReleaseSRWLockExclusive(&s_check_lock);
    check_trace_tick();
}

/* The earliest armed kernel timer in virtual units, SERIAL_NEVER when none (xb_serial.h's time jump). */
static s64 check_timer_due(void)
{
    s64 best = SERIAL_NEVER;
    AcquireSRWLockShared(&s_handle_lock);
    for (u32 i = 0; i < (u32)s_handle_n; ++i) {
        s64 d = s_timer[i].next - 125912016000000000LL, v;
        if (!s_timer[i].next) continue;
        v = d / 10000000 * VIRT_HZ + (d % 10000000 * VIRT_HZ + 9999999) / 10000000;
        if (v < best) best = v;
    }
    ReleaseSRWLockShared(&s_handle_lock);
    return best;
}

/* As on the original Xbox, advance virtual time when every game thread
 * waits. The audio and display callbacks themselves are not game threads.
 * Give a just-signalled waiter a chance to leave the kernel before advancing. */
static void check_idle(s64 before)
{
    static unsigned advances;
    if (s_running || before != check_now()) return;
    host_virt_to_tick();
    xb_time_stamp_update();
    check_timers();
    WakeAllConditionVariable(&s_check_changed);
    if (++advances <= 4 || advances % 300 == 0)
        port_log("check clock: %u idle ticks by frame %u\n", advances, xb_frame_number());
}

static void check_until(s64 due)
{
    AcquireSRWLockExclusive(&s_check_lock);
    while (check_now() < due) {
        s64 before = check_now();
        if (!SleepConditionVariableSRW(&s_check_changed, &s_check_lock, 2, 0))
            check_idle(before);
    }
    ReleaseSRWLockExclusive(&s_check_lock);
}

static DWORD check_wait(HANDLE signal, DWORD n, const HANDLE *objects, BOOL all, DWORD ms)
{
    s64 due = check_now() + (s64)ms * (VIRT_HZ / 1000);
    if (!objects) {
        check_until(due);
        return WAIT_TIMEOUT;
    }
    /* Native waits keep their original wake semantics. The slice is for
     * rechecking the guest deadline only. Signal exactly once. */
    for (;;) {
        s64 before = check_now();
        DWORD slice = before < due ? 2 : 0;
        DWORD got = signal ? SignalObjectAndWait(signal, *objects, slice, FALSE)
                           : WaitForMultipleObjects(n, objects, all, slice);
        if (!slice || got != WAIT_TIMEOUT) return got;
        signal = NULL;
        AcquireSRWLockExclusive(&s_check_lock);
        check_idle(before);
        ReleaseSRWLockExclusive(&s_check_lock);
    }
}

/* Match the polling increment in xbox_x86/xbp_call.c. This kit has
 * guest call safe points, not a translator hook on backward jumps. */
static void check_poll(void)
{
    static __declspec(thread) unsigned calls;
    if (++calls & 0x3fffu) return;
    AcquireSRWLockExclusive(&s_check_lock);
    *host_virt_ptr() += VIRT_HZ / 10000u;
    xb_time_stamp_update();
    check_timers();
    WakeAllConditionVariable(&s_check_changed);
    ReleaseSRWLockExclusive(&s_check_lock);
}
