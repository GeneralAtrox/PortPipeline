/* xb_imports_krnl.h's krnl_call, ExCreateThread (one translation unit with xb_imports.c, for its helpers; here for the 400-line cap) */

/* A guest thread's object is signalled when its guest code ends (it returns, or ExTerminateThread), as the console's kernel signals it, not
 * when Windows has finished tearing the host thread down. That teardown is the host's (DLL detach notices under the loader lock, the
 * driver's and any injected overlay's per-thread clean-up) and it can take seconds: Kameo's render thread stops its periodic worker
 * (826d3818; 826d3b00 sets its event, 826d3a58 then waits on the thread's handle) and the intro froze 3-37 s in some runs, with the
 * worker's guest code long returned ("has ended" in the stack dump). A guest wait on a thread's handle therefore waits on the thread's
 * "done" event (guest_wait, xb_long_wait.h). Check runs keep the host handle: their waits are turns (xb_serial.h). A teardown that takes
 * longer than the long-wait limit is logged (thread_done_set). */
#define DONE_MAX 256u
static struct { HANDLE thread, done; } s_done[DONE_MAX];
static volatile LONG s_done_n;   /* slots ever used: none, and a wait does not look */
static SRWLOCK s_done_lock = SRWLOCK_INIT;
static __declspec(thread) HANDLE t_done;

static void thread_done_add(HANDLE thread, HANDLE done)
{
    u32 i;
    AcquireSRWLockExclusive(&s_done_lock);
    for (i = 0; i < DONE_MAX && s_done[i].thread; i++) {}
    if (i < DONE_MAX) {
        s_done[i].thread = thread, s_done[i].done = done;
        if ((LONG)i >= s_done_n) s_done_n = (LONG)i + 1;
    }
    ReleaseSRWLockExclusive(&s_done_lock);
    if (i == DONE_MAX) CloseHandle(done);   /* full: this thread is waited on by its host handle, as before */
}

static HANDLE thread_done_of(HANDLE h)
{
    LONG i, n = s_done_n;
    HANDLE d = h;
    if (!n || !h) return h;
    AcquireSRWLockShared(&s_done_lock);
    for (i = 0; i < n; i++)
        if (s_done[i].thread == h) { d = s_done[i].done; break; }
    ReleaseSRWLockShared(&s_done_lock);
    return d;
}

static void thread_done_forget(HANDLE h)   /* handle_close: the host handle's value may be given to another object next */
{
    LONG i, n = s_done_n;
    HANDLE d = NULL;
    if (!n || !h) return;
    AcquireSRWLockExclusive(&s_done_lock);
    for (i = 0; i < n; i++)
        if (s_done[i].thread == h) { d = s_done[i].done; s_done[i].thread = s_done[i].done = NULL; break; }
    ReleaseSRWLockExclusive(&s_done_lock);
    if (d) CloseHandle(d);
}

typedef struct { HANDLE self; LARGE_INTEGER at; DWORD tid; } DoneWatch;

static void CALLBACK thread_gone_late(void *p, BOOLEAN timed_out)
{
    DoneWatch *w = (DoneWatch *)p;
    LARGE_INTEGER now, f;
    QueryPerformanceCounter(&now), QueryPerformanceFrequency(&f);
    (void)timed_out;
    if (now.QuadPart - w->at.QuadPart > lw_limit())
        port_log("long wait: host thread %lu took %.2f s to end after its guest code ended (Windows' teardown; the guest saw it end at once)\n",
                 w->tid, (double)(now.QuadPart - w->at.QuadPart) / (double)f.QuadPart);
    CloseHandle(w->self);
    free(w);
}

static void thread_done_set(void)
{
    DoneWatch *w;
    HANDLE wait;
    if (!t_done) return;
    SetEvent(t_done);
    if (!lw_limit() || (w = (DoneWatch *)malloc(sizeof *w)) == 0) return;
    w->tid = GetCurrentThreadId();
    QueryPerformanceCounter(&w->at);
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &w->self, SYNCHRONIZE, FALSE, 0)) { free(w); return; }
    if (!RegisterWaitForSingleObject(&wait, w->self, thread_gone_late, w, INFINITE, WT_EXECUTEONLYONCE)) CloseHandle(w->self), free(w);
}

/* A thread's end, returned or ExTerminateThread: the exit status, then the signal state a wait or GetExitCodeThread reads */
static void thread_ended(u32 pcr, u32 status)
{
    u32 kt = pcr ? rd32(pcr + 0x100u) : 0;
    if (t_guest) InterlockedDecrement(&s_running);
    suspend_thread_exit();
    xb_d3d_thread_end();
    if (kt) {
        wr32(kt + 0x140u, status);
        MemoryBarrier();
        wr32(kt + 4u, 1);
    }
    thread_done_set();   /* the guest's thread object is signalled now, before the host thread's teardown */
    serial_exit();   /* last: the turn passes once the exit is written */
}

/* A guest thread: a host thread, its own guest stack, and its own processor block. */
typedef struct { u32 entry, r3, r4, sp, pcr, start; int slot; HANDLE done; } XbThread;   /* start: ExCreateThread's own start routine (XB_WAIT_STATS names) */

static DWORD WINAPI guest_thread(LPVOID p)
{
    XbThread t = *(XbThread *)p;
    TcArgs a;
    free(p);
    t_done = t.done;
    xb_serial_attach(t.slot);
    if (s_check) { t_guest = 1; InterlockedIncrement(&s_running); }
    ws_thread_start(t.start);
    xb_databp_thread();
    tc_r13 = t.pcr;
    memset(&a, 0, sizeof a);
    a.r[0] = t.r3;
    a.r[1] = t.r4;
    a.sp[0] = t.sp;
    thread_ended(t.pcr, (u32)tc_call(t.entry, &a));
    return 0;
}

/* Host threads made before play and parked, for ExCreateThread. A new host thread first runs Windows' loader work, and while the display driver's
 * idle-priority shader compilers hold that up it can take seconds: Kameo stood still for 2 to 64 s waiting on a worker that had not begun. A parked
 * thread is past that. Each one serves one guest thread and ends with it, never a second: the guest sees the host thread's own handle, id, priority
 * and TLS, and the kit keeps much state per thread, so a reused one would carry the last guest thread's. pool_keeper makes the replacements, so a
 * slow start holds up nobody. None parked (more than POOL_N threads in one stall): CreateThread, as before. Parked threads hold no lock and wait on an
 * event, so ExitProcess ends them. Not used on the fixed clock or in check runs, whose threads are made in turn order. XB_THREAD_POOL=0: none */
#define POOL_N 8u
typedef struct { HANDLE thread, go; DWORD id; XbThread *job; volatile LONG parked; } PoolThread;
static PoolThread *s_pool[POOL_N];
static SRWLOCK s_pool_lock = SRWLOCK_INIT;
static HANDLE s_pool_taken;   /* set when a slot empties; NULL: no pool */

static DWORD WINAPI pool_thread(LPVOID p)
{
    PoolThread *w = (PoolThread *)p;
    XbThread *job;
    InterlockedExchange(&w->parked, 1);
    WaitForSingleObject(w->go, INFINITE);
    job = w->job;
    CloseHandle(w->go);
    free(w);
    return guest_thread(job);
}

static void pool_fill(void)   /* one caller at a time: xb_thread_pool_start, then only pool_keeper */
{
    for (u32 i = 0; i < POOL_N; i++) {
        PoolThread *w;
        AcquireSRWLockShared(&s_pool_lock);
        w = s_pool[i];
        ReleaseSRWLockShared(&s_pool_lock);
        if (w) continue;
        if ((w = (PoolThread *)calloc(1, sizeof *w)) == 0) return;
        w->go = CreateEventA(NULL, FALSE, FALSE, NULL);
        w->thread = w->go ? CreateThread(NULL, 16u << 20, pool_thread, w, STACK_SIZE_PARAM_IS_A_RESERVATION, &w->id) : NULL;
        if (!w->thread) {
            if (w->go) CloseHandle(w->go);
            free(w);
            return;
        }
        AcquireSRWLockExclusive(&s_pool_lock);
        s_pool[i] = w;
        ReleaseSRWLockExclusive(&s_pool_lock);
    }
}

static DWORD WINAPI pool_keeper(LPVOID unused)
{
    (void)unused;
    for (;;) {
        WaitForSingleObject(s_pool_taken, INFINITE);
        pool_fill();
    }
}

void xb_thread_pool_start(void)   /* port_main, before the display and its driver start */
{
    const char *e = getenv("XB_THREAD_POOL");
    HANDLE keeper;
    if ((e && e[0] == '0') || host_fixed_clock() || (s_pool_taken = CreateEventA(NULL, FALSE, FALSE, NULL)) == 0) return;
    pool_fill();
    if ((keeper = CreateThread(NULL, 0, pool_keeper, NULL, 0, NULL)) != NULL) CloseHandle(keeper);
}

/* A parked thread for job, its handle and id the caller's; it runs once *go is set. held: suspended first, so NtResumeThread starts it as it does a
 * thread made suspended (GetThreadContext returns only when the suspension has taken effect). NULL: none is parked */
static HANDLE pool_take(XbThread *job, int held, DWORD *id, HANDLE *go)
{
    static LONG said;
    HANDLE h = NULL;
    if (!s_pool_taken || s_check) return NULL;
    AcquireSRWLockExclusive(&s_pool_lock);
    for (u32 i = 0; i < POOL_N && !h; i++) {
        PoolThread *w = s_pool[i];
        if (!w || !w->parked) continue;
        if (held) {
            CONTEXT c;
            c.ContextFlags = CONTEXT_CONTROL;
            if (SuspendThread(w->thread) == (DWORD)-1) continue;
            (void)GetThreadContext(w->thread, &c);
        }
        w->job = job;
        h = w->thread, *id = w->id, *go = w->go;
        s_pool[i] = NULL;
    }
    ReleaseSRWLockExclusive(&s_pool_lock);
    SetEvent(s_pool_taken);
    if (!h && InterlockedIncrement(&said) <= 8) port_log("import ExCreateThread: no parked host thread left, one made now\n");
    return h;
}

/* ExCreateThread(HANDLE *out, stack size, u32 *id out, xapi start-up, start, context, flags): first stop 82329534, r3 a stack
 * slot, r4 0, r5 0, r6 821bb250. The start-up is the game's own wrapper: it takes the start and the context in r3 and r4 and
 * calls the start. Flag bit 0 is created suspended (the kernel's X_CREATE_SUSPENDED); the top byte is a processor mask: the
 * host places the thread, the block says that processor */
static int ex_create_thread(const TcArgs *a, u64 *r3)
{
    u32 stack = (u32)a->r[1] < 0x40000u ? 0x40000u : (u32)a->r[1], pcr;
    u32 xapi = (u32)a->r[3], start = (u32)a->r[4], ctx = (u32)a->r[5], flags = (u32)a->r[6];
    XbThread *t = (XbThread *)malloc(sizeof *t);
    DWORD id = 0;
    HANDLE h, go = NULL;
    t->entry = xapi ? xapi : start;
    t->start = start;
    t->r3 = xapi ? start : ctx;
    t->r4 = xapi ? ctx : 0;
    t->sp = xb_alloc(stack) + stack - 0x100u;
    t->slot = serial_reserve(flags & 1u);
    t->done = (u32)a->r[0] && !s_check && thread_done_on() ? CreateEventA(NULL, TRUE, FALSE, NULL) : NULL;
    h = pool_take(t, (int)(flags & 1u), &id, &go);
    if (!h) h = CreateThread(NULL, 16u << 20, guest_thread, t, CREATE_SUSPENDED | STACK_SIZE_PARAM_IS_A_RESERVATION, &id);
    if (!h) xb_stop("import_failed", "CreateThread", GetLastError());
    serial_named(t->slot, id);
    if (t->done) thread_done_add(h, t->done);   /* before the thread can run: its end may come first */
    pcr = new_processor_block(serial_tid(t->slot, id));
    t->pcr = pcr;
    set_processor(pcr, flags >> 24);
    if ((u32)a->r[0]) {
        u32 g = handle_new(h);
        AcquireSRWLockExclusive(&s_handle_lock);
        s_thread_pcr[(g - HANDLE_BASE) >> 2] = pcr;
        ReleaseSRWLockExclusive(&s_handle_lock);
        wr32((u32)a->r[0], g);
    }
    if ((u32)a->r[2]) wr32((u32)a->r[2], serial_tid(t->slot, id));
    port_log("import ExCreateThread start %08x context %08x flags %x stack %x: guest thread %u\n", start, ctx, flags, stack, id);
    if (go) SetEvent(go);   /* a parked thread: job is complete now; the thread closes the event */
    else if (!(flags & 1u)) ResumeThread(h);
    *r3 = 0;
    return 1;
}

/* Only the two adjacent priority levels are exposed. Pin the handle slot
 * through SetThreadPriority so close and token reuse cannot retarget it. */
static void thread_priority(u32 object, s32 delta)
{
    int priority = delta > 0 ? THREAD_PRIORITY_ABOVE_NORMAL :
                   delta < 0 ? THREAD_PRIORITY_BELOW_NORMAL : THREAD_PRIORITY_NORMAL;
    if (!s_thread_prio) return;
    if (object == 0xFFFFFFFEu || (tc_r13 && rd32(tc_r13 + 0x100u) == object)) {
        SetThreadPriority(GetCurrentThread(), priority);
        return;
    }
    AcquireSRWLockShared(&s_handle_lock);
    for (u32 i = 0; i < (u32)s_handle_n; ++i) {
        if (s_thread_pcr[i] && (object == s_thread_pcr[i] + 0x1000u || object == HANDLE_BASE + 4u * i)) {
            SetThreadPriority(s_handles[i], priority);
            break;
        }
    }
    ReleaseSRWLockShared(&s_handle_lock);
}
