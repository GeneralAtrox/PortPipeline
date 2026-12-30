/* xb_imports.c. Only wait on an address when we control the matching release.
 * The single-object fast path has no deadline. Timed waits, polling, atomic
 * signal-and-wait and wait sets keep the existing Windows/virtual clock path. */
#pragma once
#pragma comment(lib, "synchronization.lib")

static void spin_acquire(volatile LONG *word)
{
    LONG held;
    while ((held = InterlockedCompareExchange(word, 1, 0)) != 0) {
        /* Also tolerate translated stores that unlock without an import. */
        WaitOnAddress(word, &held, sizeof held, 1);
    }
}

static void spin_release(volatile LONG *word)
{
    InterlockedExchange(word, 0);
    if (s_wait_fast) WakeByAddressSingle((void *)word);
}

/* Hold the lock from the unsuccessful poll through registration. A grant
 * belongs to its waiter even if the setter immediately resets the event.
 * Manual events use one generation for every waiter. Auto events and
 * semaphore credits go to individual waiters, including back-to-back sets. */
static DWORD kevent_wait(HostEvent *e)
{
    FastWait w = {NULL, 0};
    volatile LONG *address;
    LONG old;
    AcquireSRWLockExclusive(&e->lock);
    DWORD got = WaitForSingleObject(e->h, 0);
    if (got != WAIT_TIMEOUT) {
        ReleaseSRWLockExclusive(&e->lock);
        return got;
    }
    if (e->type == 0) {
        address = &e->epoch;
    } else {
        address = &w.ready;
        if (e->last) e->last->next = &w;
        else e->first = &w;
        e->last = &w;
    }
    old = *address;
    ReleaseSRWLockExclusive(&e->lock);
    while (InterlockedCompareExchange(address, old, old) == old)
        WaitOnAddress(address, &old, sizeof old, INFINITE);
    /* Finish the wake before its address can leave this thread's stack. */
    AcquireSRWLockShared(&e->lock);
    ReleaseSRWLockShared(&e->lock);
    return WAIT_OBJECT_0;
}

static void kevent_grant(HostEvent *e)
{
    FastWait *w = e->first;
    if ((e->first = w->next) == 0) e->last = NULL;
    InterlockedExchange(&w->ready, 1);
    WakeByAddressSingle((void *)&w->ready);
}

static LONG kevent_signal(HostEvent *e, LONG count)
{
    LONG before = 0;
    WS_SIGNAL(e->h);
    if (s_wait_fast) AcquireSRWLockExclusive(&e->lock);
    if (e->type == 5u) {
        /* Windows enforces the limit, returns the previous count and may
         * satisfy wait sets first. Reserve only credits we actually got. */
        if (ReleaseSemaphore(e->h, count, &before) && s_wait_fast)
            while (e->first && WaitForSingleObject(e->h, 0) == WAIT_OBJECT_0) kevent_grant(e);
    } else if (s_wait_fast && e->first) {
        kevent_grant(e);
    } else if (SetEvent(e->h) && s_wait_fast && !e->type) {
        InterlockedIncrement(&e->epoch);
        WakeByAddressAll((void *)&e->epoch);
    }
    if (s_wait_fast) ReleaseSRWLockExclusive(&e->lock);
    return before;
}

static void kevent_reset(HostEvent *e)
{
    if (s_wait_fast) AcquireSRWLockExclusive(&e->lock);
    ResetEvent(e->h);
    if (s_wait_fast) ReleaseSRWLockExclusive(&e->lock);
}

static u32 wait_host(HostEvent *e, u32 timeout_p)
{
    DWORD ms = INFINITE, r;
    HANDLE h = e->h;
    if (timeout_p) {
        s64 t = (s64)rd64(timeout_p);
        ms = t >= 0 ? 0 : (DWORD)(((u64)0 - (u64)t + 9999) / 10000);
    }
    LONG64 t0 = ws_start();
    if (ms) xb_wait_enter();
    if (s_wait_fast && !timeout_p) {
        LARGE_INTEGER a = {0};
        LONG64 lim = lw_limit();
        if (lim || t_pacer) QueryPerformanceCounter(&a);
        r = kevent_wait(e);
        if (lim || t_pacer) wait_elapsed(a, lim, 1, &h, ms, r);
    } else r = guest_wait(NULL, 1, &h, FALSE, ms);
    if (ms) xb_wait_leave();
    if (r != WAIT_TIMEOUT) ws_waited(t0, h, 0);
    return r == WAIT_TIMEOUT ? 0x102u : 0u;
}
