/* xb_imports.c, synchronization, tokens, thread pause and text helpers (one translation unit with it; here for the 400-line cap). */

/* A guest critical section's host one, made on first use under a lock: two threads entering one the game never initialised (a
 * static, or one RtlInitializeCriticalSectionAndSpinCount set up) could each make it and both be inside. */
typedef struct { volatile LONG made; CRITICAL_SECTION cs; } HostCs;

static CRITICAL_SECTION *cs_of(u32 guest)
{
    static SRWLOCK lock = SRWLOCK_INIT;
    HostCs *h = (HostCs *)xb_host_object(guest, sizeof *h);
    if (h->made) return &h->cs;
    AcquireSRWLockExclusive(&lock);
    if (!h->made) { InitializeCriticalSection(&h->cs); h->made = 1; }
    ReleaseSRWLockExclusive(&lock);
    return &h->cs;
}

/* The critical section each waiting thread is held at, for the watchdog's dump (xb_cs_waits_dump): which thread owns it. */
static struct { DWORD tid; u32 guest; } s_cs_wait[64];
static LONG s_cs_wait_n;
static __declspec(thread) int s_cs_slot = -1;
static __declspec(thread) int t_cs_depth;

static u32 *cs_wait_slot(void)
{
    if (s_cs_slot < 0) {
        LONG n = InterlockedIncrement(&s_cs_wait_n) - 1;
        if (n >= 64) return NULL;
        s_cs_wait[n].tid = GetCurrentThreadId();
        s_cs_slot = (int)n;
    }
    return &s_cs_wait[s_cs_slot].guest;
}

void xb_cs_waits_dump(void)
{
    LONG i, n = s_cs_wait_n < 64 ? s_cs_wait_n : 64;
    for (i = 0; i < n; i++) {
        u32 g = s_cs_wait[i].guest;
        CRITICAL_SECTION *c;
        if (!g) continue;
        c = cs_of(g);
        port_log("guest thread %lu waits for critical section %08x: owner host thread %lu, entered %ld times\n", s_cs_wait[i].tid, g,
                 (DWORD)(UINT_PTR)c->OwningThread, c->RecursionCount);
    }
}

/* Kernel handles the game holds: tokens starting at HANDLE_BASE, backed by host handles in s_handles. */
#define HANDLE_BASE 0x7FFE2000u
#define HANDLE_MAX 4096u
static HANDLE s_handles[HANDLE_MAX];
static unsigned char s_handle_live[HANDLE_MAX];
static SRWLOCK s_handle_lock = SRWLOCK_INIT;
static volatile LONG s_handle_n;
/* Armed relative NT timers by handle slot, protected by s_handle_lock. */
static struct { s64 next; LONG period; } s_timer[HANDLE_MAX];
static struct { u32 up[2]; } s_handle_by[HANDLE_MAX];   /* the guest callers that made each handle (xb_long_wait.h) */

static u32 handle_new(HANDLE h)
{
    u32 n = HANDLE_MAX, i;
    AcquireSRWLockExclusive(&s_handle_lock);
    if ((u32)s_handle_n < HANDLE_MAX) {
        n = (u32)InterlockedIncrement(&s_handle_n) - 1u;
    } else {
        for (i = 0; i < HANDLE_MAX; i++)
            if (!s_handle_live[i]) { n = i; break; }
    }
    if (n < HANDLE_MAX) {
        s_handles[n] = h;
        s_handle_live[n] = 1;
        s_handle_by[n].up[0] = xb_caller(0), s_handle_by[n].up[1] = xb_caller(1);
    }
    ReleaseSRWLockExclusive(&s_handle_lock);
    if (n >= HANDLE_MAX) xb_stop("out_of_memory", "kernel handles", n);
    return HANDLE_BASE + 4u * n;
}

u32 xb_token_new(void) { return handle_new(NULL); }

static HANDLE host_handle(u32 guest)
{
    u32 n = (guest - HANDLE_BASE) >> 2;
    HANDLE h;
    if (guest < HANDLE_BASE || (guest & 3u) || n >= (u32)s_handle_n)
        xb_stop("bad_handle", "a kernel handle the port did not give", guest);
    AcquireSRWLockShared(&s_handle_lock);
    h = s_handles[n];
    ReleaseSRWLockShared(&s_handle_lock);
    return h;
}

static void handle_drop_source(u32 guest)
{
    u32 n = (guest - HANDLE_BASE) >> 2;
    if (guest < HANDLE_BASE || (guest & 3u) || n >= (u32)s_handle_n) return;
    AcquireSRWLockExclusive(&s_handle_lock);
    s_timer[n].next = 0;
    s_handles[n] = NULL;
    s_handle_live[n] = 0;
    ReleaseSRWLockExclusive(&s_handle_lock);
}

static void thread_done_forget(HANDLE h);   /* xb_imports_thread.h */

static u32 handle_close(u32 guest)
{
    u32 n = (guest - HANDLE_BASE) >> 2;
    HANDLE h = NULL;
    int live;
    if (!guest) return 0xC0000008u;
    if (guest < HANDLE_BASE || (guest & 3u) || n >= (u32)s_handle_n)
        xb_stop("bad_handle", "a kernel handle the port did not give", guest);
    AcquireSRWLockExclusive(&s_handle_lock);
    live = s_handle_live[n];
    h = s_handles[n];
    s_timer[n].next = 0;
    s_handles[n] = NULL;
    s_handle_live[n] = 0;
    ReleaseSRWLockExclusive(&s_handle_lock);
    if (!live) return 0xC0000008u;
    xb_content_token_closed(guest);
    xb_net_closed(guest);
    thread_done_forget(h);
    if (h) CloseHandle(h);
    return 0;
}

/* Set on the host thread that runs the console's vertical blank interrupt. A callback there can fire before the game has made what it signals:
 * Too Human installs 829a4a88 before the event at [[833332e0] +0x4c] +0x954, and the first blanks find 0x30303030 -> STATUS_INVALID_HANDLE. */
static __declspec(thread) int s_interrupt;

static int handle_given(u32 guest)
{
    u32 n = (guest - HANDLE_BASE) >> 2;
    if (guest >= HANDLE_BASE && !(guest & 3u) && n < (u32)s_handle_n && s_handle_live[n]) return 1;
    if (!s_interrupt) return 1;
    {
        static volatile long logged;
        if (!InterlockedExchange(&logged, 1))
            port_log("vblank callback: handle %08x the port did not give, answered STATUS_INVALID_HANDLE as the kernel does\n", guest);
    }
    return 0;
}

void xb_token_set_event(u32 token) { HANDLE e = host_handle(token); ws_signal(e); if (e) SetEvent(e); }

/* NtSuspendThread / NtResumeThread. Host SuspendThread could freeze a thread inside a CRT or host lock, so a suspended guest thread
 * parks cooperatively at its next guest call outside guest critical sections and spinlocks (t_cs_depth == 0), or stays parked on exit
 * from a blocking kernel wait. thread_suspend waits until the target thread has parked or entered a blocking wait before returning. */
#define SUSPEND_MAX 256u
typedef struct {
    DWORD tid;
    volatile LONG count;
    LONG parked;
    LONG in_wait;
    CONDITION_VARIABLE wake_cv;
    CONDITION_VARIABLE parked_cv;
} XbSuspend;
static XbSuspend s_suspend[SUSPEND_MAX];
static SRWLOCK s_suspend_lock = SRWLOCK_INIT;
static __declspec(thread) XbSuspend *t_suspend;
volatile long xb_suspends;

static XbSuspend *suspend_of(DWORD tid, int make)
{
    XbSuspend *s = NULL;
    unsigned i;
    AcquireSRWLockExclusive(&s_suspend_lock);
    for (i = 0; i < SUSPEND_MAX && !s; i++)
        if (s_suspend[i].tid == tid) s = &s_suspend[i];
    for (i = 0; i < SUSPEND_MAX && !s && make; i++)
        if (!s_suspend[i].tid) {
            s = &s_suspend[i];
            memset(s, 0, sizeof *s);
            s->tid = tid;
            InitializeConditionVariable(&s->wake_cv);
            InitializeConditionVariable(&s->parked_cv);
        }
    ReleaseSRWLockExclusive(&s_suspend_lock);
    if (!s && make) xb_stop("out_of_memory", "more than 256 guest threads tracked for suspend", tid);
    return s;
}

static void suspend_thread_exit(void)
{
    XbSuspend *s = t_suspend;
    t_suspend = NULL;
    t_cs_depth = 0;
    if (!s) s = suspend_of(GetCurrentThreadId(), 0);
    if (!s) return;
    AcquireSRWLockExclusive(&s_suspend_lock);
    if (s->count > 0) InterlockedDecrement(&xb_suspends);
    s->count = 0;
    s->parked = 0;
    s->in_wait = 0;
    s->tid = 0;
    WakeAllConditionVariable(&s->parked_cv);
    WakeAllConditionVariable(&s->wake_cv);
    ReleaseSRWLockExclusive(&s_suspend_lock);
}

void xb_thread_safe_point(void)
{
    XbSuspend *s;
    if (s_check) check_safe_point();
    if (t_cs_depth > 0 || !xb_suspends) return;
    s = t_suspend;
    if (!s) {
        s = suspend_of(GetCurrentThreadId(), 1);
        t_suspend = s;
    }
    if (s->count <= 0) return;
    AcquireSRWLockExclusive(&s_suspend_lock);
    if (s->count > 0 && t_cs_depth == 0) {
        if (t_guest && !s->in_wait) InterlockedDecrement(&s_running);
        s->parked = 1;
        WakeAllConditionVariable(&s->parked_cv);
        while (s->count > 0)
            serial_cv_wait(&s->wake_cv, &s_suspend_lock);
        s->parked = 0;
        if (t_guest && !s->in_wait) InterlockedIncrement(&s_running);
    }
    ReleaseSRWLockExclusive(&s_suspend_lock);
}

static int thread_held(void)
{
    XbSuspend *s = t_suspend ? t_suspend : (t_suspend = suspend_of(GetCurrentThreadId(), 1));
    return s->count > 0;
}

static void xb_wait_enter(void)
{
    XbSuspend *s = t_suspend ? t_suspend : (t_suspend = suspend_of(GetCurrentThreadId(), 1));
    AcquireSRWLockExclusive(&s_suspend_lock);
    if (t_guest && !s->in_wait) InterlockedDecrement(&s_running);
    s->in_wait++;
    if (s->count > 0) WakeAllConditionVariable(&s->parked_cv);
    ReleaseSRWLockExclusive(&s_suspend_lock);
}

static void xb_wait_leave(void)
{
    XbSuspend *s = t_suspend;
    if (!s) return;
    AcquireSRWLockExclusive(&s_suspend_lock);
    s->in_wait--;
    if (t_guest && !s->in_wait) InterlockedIncrement(&s_running);
    if (s->count > 0 && t_cs_depth == 0 && s->in_wait == 0) {
        if (t_guest && !s->in_wait) InterlockedDecrement(&s_running);
        s->parked = 1;
        WakeAllConditionVariable(&s->parked_cv);
        while (s->count > 0)
            serial_cv_wait(&s->wake_cv, &s_suspend_lock);
        s->parked = 0;
        if (t_guest && !s->in_wait) InterlockedIncrement(&s_running);
    }
    ReleaseSRWLockExclusive(&s_suspend_lock);
}

static u32 thread_suspend(HANDLE h)
{
    DWORD tid = GetThreadId(h), self = GetCurrentThreadId();
    XbSuspend *s = suspend_of(tid, 1);
    u32 prev;
    AcquireSRWLockExclusive(&s_suspend_lock);
    prev = (u32)InterlockedIncrement(&s->count) - 1u;
    if (!prev) InterlockedIncrement(&xb_suspends);
    if (tid != self && !s_serial) {
        while (s->count > 0 && !s->parked && !s->in_wait)
            if (!SleepConditionVariableSRW(&s->parked_cv, &s_suspend_lock, 250, 0)) break;
    }
    ReleaseSRWLockExclusive(&s_suspend_lock);
    if (tid == self) xb_thread_safe_point();
    return prev;
}

static int thread_resume(HANDLE h, u32 *prev)
{
    XbSuspend *s = suspend_of(GetThreadId(h), 0);
    LONG c;
    if (!s) return 0;
    AcquireSRWLockExclusive(&s_suspend_lock);
    if (s->count <= 0) {
        ReleaseSRWLockExclusive(&s_suspend_lock);
        return 0;
    }
    c = InterlockedDecrement(&s->count);
    *prev = (u32)c + 1u;
    if (!c) {
        InterlockedDecrement(&xb_suspends);
        WakeAllConditionVariable(&s->wake_cv);
    }
    ReleaseSRWLockExclusive(&s_suspend_lock);
    return 1;
}

static void cs_enter_guest(u32 guest)
{
    CRITICAL_SECTION *c = cs_of(guest);
    for (;;) {
        if (!TryEnterCriticalSection(c)) {
            u32 *w = cs_wait_slot();
            unsigned long owner = (unsigned long)(ULONG_PTR)c->OwningThread;
            LONG64 t0 = ws_start();
            if (w) *w = guest;
            xb_wait_enter();
            serial_enter_cs(c);
            if (w) *w = 0;
            ws_waited(t0, 0, owner);
            if (t_cs_depth == 0 && c->RecursionCount == 1 && xb_suspends && thread_held()) {
                LeaveCriticalSection(c);
                xb_wait_leave();
                continue;
            }
            t_cs_depth++;
            xb_wait_leave();
            return;
        }
        if (t_cs_depth == 0 && c->RecursionCount == 1 && xb_suspends && thread_held()) {
            LeaveCriticalSection(c);
            xb_thread_safe_point();
            continue;
        }
        t_cs_depth++;
        return;
    }
}

static void cs_leave_guest(u32 guest)
{
    LeaveCriticalSection(cs_of(guest));
    if (t_cs_depth > 0 && --t_cs_depth == 0 && xb_suspends) xb_thread_safe_point();
}

static void spin_leave_guest(void)
{
    if (t_cs_depth > 0 && --t_cs_depth == 0 && xb_suspends) xb_thread_safe_point();
}

/* In-place guest KEVENT (type 0 manual, 1 auto) or KSEMAPHORE (type 5). Recreated when re-initialised or recycled as another type. */
typedef struct { HANDLE h; u32 type; } HostEvent;
static SRWLOCK s_kevent_lock = SRWLOCK_INIT;

static HANDLE kevent_make(u32 guest, u32 type)
{
    if (type == 5u) return CreateSemaphoreA(NULL, (LONG)rd32(guest + 4), (LONG)rd32(guest + 16), NULL);
    if (type > 1u) xb_stop("wait_object", "a waitable structure that is neither an event nor a semaphore", type);
    return CreateEventA(NULL, type == 0u, rd32(guest + 4) != 0, NULL);
}

static void kevent_init(u32 guest)
{
    HostEvent *e = (HostEvent *)xb_host_object(guest, sizeof *e);
    u32 type = rd8(guest);
    AcquireSRWLockExclusive(&s_kevent_lock);
    if (e->h) CloseHandle(e->h);
    e->type = type;
    e->h = kevent_make(guest, type);
    ReleaseSRWLockExclusive(&s_kevent_lock);
}

static HANDLE kevent_of(u32 guest)
{
    HostEvent *e = (HostEvent *)xb_host_object(guest, sizeof *e);
    u32 type = rd8(guest);
    HANDLE h;
    AcquireSRWLockShared(&s_kevent_lock);
    h = (e->h && e->type == type) ? e->h : NULL;
    ReleaseSRWLockShared(&s_kevent_lock);
    if (h) return h;
    AcquireSRWLockExclusive(&s_kevent_lock);
    type = rd8(guest);
    if (!e->h || e->type != type) {
        if (e->h) CloseHandle(e->h);
        e->type = type;
        e->h = kevent_make(guest, type);
    }
    h = e->h;
    ReleaseSRWLockExclusive(&s_kevent_lock);
    return h;
}

static u32 wait_host(HANDLE h, u32 timeout_p)
{
    DWORD ms = INFINITE, r;
    LONG64 t0;
    if (timeout_p) {
        s64 t = (s64)rd64(timeout_p);
        ms = t >= 0 ? 0 : (DWORD)((-t + 9999) / 10000);
    }
    t0 = ws_start();
    if (ms) xb_wait_enter();
    r = guest_wait(NULL, 1, &h, FALSE, ms);
    if (ms) xb_wait_leave();
    if (r != WAIT_TIMEOUT) ws_waited(t0, h, 0);
    return r == WAIT_TIMEOUT ? 0x102u : 0u;
}
