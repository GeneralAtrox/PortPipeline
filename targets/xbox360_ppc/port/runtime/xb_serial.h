/* xb_imports.c (one translation unit with it): XB_SERIAL=1, with XB_CHECK_CLOCK=1 on a headless --fixed-clock check run only.
 *
 * Every host thread that runs guest code or changes guest memory (the game's threads, the entry thread, the audio and display
 * clocks, the XMA decoder) takes turns, one at a time, in a fixed order, so two runs see the same interleaving. Without it each
 * guest thread is a free-running host thread and Windows decides which job a worker takes first, how far a loader gets before
 * the main thread looks, and which of several objects a wait sees first: two runs of one build differ from the first frames on.
 *
 * Each guest thread stays a host thread (its own stack, TLS and processor block). A baton passes between them:
 * - at the guest call safe point, every SERIAL_SLICE dispatched calls (xb_call.c calls xb_thread_safe_point on each one while
 *   xb_suspends is raised, which XB_CHECK_CLOCK does for the whole run),
 * - where a wait, sleep, critical section, spin lock, suspension or the audio, display or XMA clock would block on the host.
 * The next holder is the next live slot in creation order. A blocked thread, given its turn, probes its objects with a zero
 * timeout (only the holder runs, so the answer is the same in every run) and passes the baton on if still blocked. When every
 * live slot fails in a row with nothing run in between, virtual time jumps to the earliest deadline among them and the kernel
 * timers; no deadline at all is a deadlock and the run stops with the threads dumped (an assert, not a hang).
 *
 * Off (the default, and every play run) s_serial is 0: the hooks are a test of it on paths that already block (a contended lock,
 * a wait) or that only the check clock takes, and each falls through to the call it replaces.
 * XB_TRACE_FRAMES=N (check runs): up to frame N, each thread's guest calls at every tick and the outcome of every wait.
 * XB_STATE_HASH=1 (check runs): a hash of the loaded image's bytes (code and static data) at every tick.
 * Nearest existing: targets/xbox_x86/port/runtime/xbp_thread.c (fibers on one host thread, slices counted at backward jumps),
 * whose turn order this follows; this kit keeps host threads, so a host event per slot replaces SwitchToFiber. */
static int s_check;
static volatile LONG s_running;
static __declspec(thread) int t_guest;
static DWORD check_wait(HANDLE signal, DWORD n, const HANDLE *objects, BOOL all, DWORD ms);

/* A prime: a poll loop of K calls per pass whose turn ends inside a lock it takes (K dividing the slice) would end every turn
 * there, so a thread waiting for that lock would never find it free (Viva Pinata's message queue, 4 calls a pass). With a
 * prime the hand-over point moves through the loop from turn to turn, the same way in every run. */
#define SERIAL_SLICE 4093u
#define SERIAL_NEVER INT64_MAX
enum { SER_MAX = 96, SS_FREE = 0, SS_HELD, SS_LIVE, SS_DONE };
typedef struct { HANDLE go; DWORD tid; int state; s64 due; } SerSlot;
static SerSlot s_ser[SER_MAX];
static int s_serial, s_ser_n;
static volatile unsigned s_ser_fails;   /* blocked turns in a row with no guest call in between; the holder alone changes it */
static u64 s_ser_turns, s_ser_jumps;
static CRITICAL_SECTION s_ser_lock;
static __declspec(thread) int t_ser = -1;   /* this host thread's slot; -1 outside the ring */
static __declspec(thread) unsigned t_ser_calls;
static __declspec(thread) u32 t_spin_a, t_spin_n;   /* xb_check_spin: the last reserved word, how often in a row */
static __declspec(thread) u64 t_spin_v;
static HANDLE s_ser_dying;   /* a thread that gave its last turn; the next holder waits for the host thread to end (its handle is a guest handle) */
static unsigned s_trace_frames;
static s64 check_timer_due(void);   /* xb_check_clock.h */
static void check_timers(void);

static s64 ser_now(void) { return (s64)*host_virt_ptr(); }

/* The thread id the game sees (its thread block's +0x14c, ExCreateThread's id): on a serial run one from the thread's slot, so
 * two runs give the game the same ids (Viva Pinata keeps them in its message queues); else the host's, as before. */
static u32 serial_tid(int slot, DWORD host) { return s_serial && slot >= 0 ? 0x1000u + 4u * (u32)slot : (u32)host; }

static void serial_begin(void)   /* xb_check_begin, on the entry thread before the game's entry point */
{
    const char *e = getenv("XB_SERIAL"), *f = getenv("XB_TRACE_FRAMES");
    s_trace_frames = f ? (unsigned)atoi(f) : 0;
    if (!e || strcmp(e, "1")) return;
    InitializeCriticalSection(&s_ser_lock);
    s_ser[0].go = CreateEventA(NULL, FALSE, FALSE, NULL);
    s_ser[0].tid = GetCurrentThreadId();
    s_ser[0].state = SS_LIVE;
    s_ser[0].due = SERIAL_NEVER;
    s_ser_n = 1;
    t_ser = 0;
    s_serial = 1;
    wr32(0x7FFF1000u + 0x14cu, serial_tid(0, 0));   /* the entry thread's block (xb_mem.c) */
    port_log("serial: guest threads take turns in creation order, a turn every %u guest calls or at a block\n", SERIAL_SLICE);
}

/* The creator (the baton holder) places a new thread in the ring before it exists: the order is the creation order. */
static int serial_reserve(int held)
{
    int i;
    if (!s_serial) return -1;
    EnterCriticalSection(&s_ser_lock);
    i = s_ser_n;
    if (i >= SER_MAX) xb_stop("serial", "more host threads run guest code than the ring holds", (u32)i);
    s_ser[i].go = CreateEventA(NULL, FALSE, FALSE, NULL);
    s_ser[i].state = held ? SS_HELD : SS_LIVE;
    s_ser[i].due = SERIAL_NEVER;
    s_ser_n = i + 1;
    LeaveCriticalSection(&s_ser_lock);
    return i;
}

int xb_serial_reserve(void) { return serial_reserve(0); }

static void serial_named(int slot, DWORD tid)
{
    if (slot >= 0) s_ser[slot].tid = tid;
}

/* A thread made suspended joins the turns when it is first resumed. */
static void serial_started(DWORD tid)
{
    if (!s_serial) return;
    EnterCriticalSection(&s_ser_lock);
    for (int i = 0; i < s_ser_n; i++)
        if (s_ser[i].tid == tid && s_ser[i].state == SS_HELD) s_ser[i].state = SS_LIVE;
    LeaveCriticalSection(&s_ser_lock);
}

/* The new host thread's first step: wait for its first turn. */
static void ser_reap(void)
{
    if (!s_ser_dying) return;
    WaitForSingleObject(s_ser_dying, INFINITE);
    CloseHandle(s_ser_dying);
    s_ser_dying = NULL;
}

void xb_serial_attach(int slot)
{
    if (slot < 0) return;
    t_ser = slot;
    WaitForSingleObject(s_ser[slot].go, INFINITE);
    ser_reap();
    s_ser_fails = 0;
}

static int ser_next(int self)
{
    for (int k = 1; k <= s_ser_n; k++) {
        int j = (self + k) % s_ser_n;
        if (s_ser[j].state == SS_LIVE) return j;
    }
    return -1;
}

/* Lock held: every live slot is blocked. Time moves to the soonest deadline; none is a deadlock. */
static void serial_jump(void)
{
    s64 due = check_timer_due(), now = ser_now();
    for (int i = 0; i < s_ser_n; i++)
        if (s_ser[i].state == SS_LIVE && s_ser[i].due < due) due = s_ser[i].due;
    s_ser_fails = 0;
    if (due == SERIAL_NEVER) {
        port_log("serial: every guest thread waits with no deadline at frame %u (%d slots)\n", xb_frame_number(), s_ser_n);
        xb_threads_dump();
        xb_stop("serial", "every guest thread waits on another and none has a deadline", (u32)s_ser_n);
    }
    if (due <= now) due = now + VIRT_HZ / 1000000u;   /* a timer whose FILETIME rounds just past the virtual time */
    *host_virt_ptr() = (u64)due;
    s_ser_jumps++;
    xb_time_stamp_update();
    check_timers();
}

/* The holder gives the next thread its turn. blocked: its wait failed, and due is the soonest it can end (SERIAL_NEVER none). */
static void serial_switch(int blocked, s64 due)
{
    int self = t_ser, next, live = 0;
    if (self < 0) return;
    EnterCriticalSection(&s_ser_lock);
    s_ser[self].due = blocked ? due : SERIAL_NEVER;
    if (!blocked) s_ser_fails = 0;
    else {
        for (int i = 0; i < s_ser_n; i++) live += s_ser[i].state == SS_LIVE;
        if (++s_ser_fails >= (unsigned)live) serial_jump();
    }
    next = ser_next(self);
    s_ser_turns++;
    LeaveCriticalSection(&s_ser_lock);
    if (next == self || next < 0) return;
    SetEvent(s_ser[next].go);
    WaitForSingleObject(s_ser[self].go, INFINITE);
    ser_reap();
}

static void serial_block(void) { serial_switch(1, SERIAL_NEVER); }

/* A thread that ends hands its turn on and never takes one again. */
static void serial_exit(void)
{
    int self = t_ser, next;
    if (!s_serial || self < 0) return;
    EnterCriticalSection(&s_ser_lock);
    s_ser[self].state = SS_DONE;
    s_ser_fails = 0;
    next = ser_next(self);
    LeaveCriticalSection(&s_ser_lock);
    t_ser = -1;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &s_ser_dying, SYNCHRONIZE, FALSE, 0))
        xb_stop("serial", "cannot keep an ending thread's handle", GetLastError());
    if (next >= 0) SetEvent(s_ser[next].go);
}

static void serial_until(s64 due)
{
    while (ser_now() < due) serial_switch(1, due);
    s_ser_fails = 0;
}

int xb_serial_sleep_ms(u32 ms)   /* the XMA decoder's pause between passes */
{
    if (!s_serial || t_ser < 0) return 0;
    serial_until(ser_now() + (s64)ms * (VIRT_HZ / 1000u));
    return 1;
}

/* A check run's random bytes (XNetRandom, network keys): a fixed-seed stream (splitmix64), taken in turn order, so two runs
 * get the same bytes. Play runs keep the host's source. */
int xb_check_random(void *out, u32 n)
{
    static u64 state = 0x5852455045415431ull;
    unsigned char *p = (unsigned char *)out;
    if (!s_check) return 0;
    for (u32 i = 0; i < n; i++) {
        if (!(i & 7u)) state += 0x9E3779B97F4A7C15ull;
        u64 z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        p[i] = (unsigned char)((z ^ (z >> 31)) >> (8u * (i & 7u)));
    }
    return 1;
}

/* Blocking host steps of the kit, each as before when off. */
static void serial_cv_wait(CONDITION_VARIABLE *cv, SRWLOCK *lock)
{
    if (!s_serial || t_ser < 0) {
        SleepConditionVariableSRW(cv, lock, INFINITE, 0);
        return;
    }
    ReleaseSRWLockExclusive(lock);
    serial_block();
    AcquireSRWLockExclusive(lock);
}

static void serial_enter_cs(CRITICAL_SECTION *c)
{
    if (!s_serial || t_ser < 0) {
        EnterCriticalSection(c);
        return;
    }
    while (!TryEnterCriticalSection(c)) serial_block();
}

/* The device context's lock (port/base/host_gfx_lock.cpp) on a serial run: a guest thread that finds it taken passes its turn
 * on as a blocked one, so the holder (a library entry making a guest callback under it, whose turn ran out) runs and lets it
 * go. gfx_lock's own wait yields to the host only, and would hold the turn for ever. Off: gfx_lock, as before. */
void gfx_lock(void);   /* port/base/host.h, present.h */
int gfx_try_lock(void);
void xb_gfx_lock(void)
{
    if (!s_serial || t_ser < 0) {
        gfx_lock();
        return;
    }
    while (!gfx_try_lock()) serial_block();
}

static int serial_spin(void)   /* 1: the turn passed on (a serial run); 0: the caller yields to the host as before */
{
    if (!s_serial || t_ser < 0) return 0;
    serial_block();
    return 1;
}

/* The check build's spin hand-over (xb_check_resv.h): SERIAL_SPIN loads with reservation in a row of one word that read one
 * value, with no guest call in between, are a wait (a call-free spin loop): the turn passes on as a blocked one. A guest call
 * starts the count again, so taking and giving back a free lock over and over is no wait. */
#define SERIAL_SPIN 256u

int xb_check_spin(u32 a, u64 v)
{
    if (!s_serial || t_ser < 0) return 0;
    if (a != t_spin_a || v != t_spin_v) {
        t_spin_a = a;
        t_spin_v = v;
        t_spin_n = 0;
        return 0;
    }
    if (++t_spin_n < SERIAL_SPIN) return 0;
    t_spin_n = 0;
    {
        static unsigned said;
        if (said < 8) {
            char st[SER_MAX + 1];
            int n = s_ser_n < SER_MAX ? s_ser_n : SER_MAX;
            for (int i = 0; i < n; i++) st[i] = "-HLD"[s_ser[i].state];
            st[n] = 0;
            said++;
            port_log("serial: slot %d spins on %08x reading %08llx at frame %u; slots %s\n", t_ser, a, (unsigned long long)v, xb_frame_number(), st);
        }
    }
    serial_block();
    return 1;
}

/* XB_TRACE_FRAMES: guest calls per thread, labelled by the thread's start routine and its place among threads with that one. */
typedef struct { u32 label, nth; volatile LONG64 calls; } TraceRow;
static TraceRow s_trace[64];
static volatile LONG s_trace_n;
static __declspec(thread) int t_trace = -1;

static void trace_call(void)
{
    if (t_trace < 0) {
        LONG i = InterlockedIncrement(&s_trace_n) - 1;
        if (i >= 64) return;
        s_trace[i].label = t_ser > 0 ? 0xFFFF0000u | (u32)t_ser : ws_me();
        for (LONG k = 0; k < i; k++) s_trace[i].nth += s_trace[k].label == s_trace[i].label;
        t_trace = (int)i;
    }
    if (t_trace < 64) InterlockedIncrement64(&s_trace[t_trace].calls);
}

/* xb_thread_safe_point on a check run: the check clock's poll, the guest call count and the turn. */
static void check_poll(void);
static void check_safe_point(void)
{
    if (t_guest) check_poll();
    if (s_trace_frames && xb_frame_number() <= s_trace_frames) trace_call();
    if (!s_serial) return;
    if (t_ser < 0) {
        static volatile LONG said;
        if (!InterlockedExchange(&said, 1)) port_log("serial: guest code on host thread %lu outside the turns\n", GetCurrentThreadId());
        return;
    }
    s_ser_fails = 0;
    t_spin_n = 0;
    if (++t_ser_calls % SERIAL_SLICE == 0) serial_switch(0, 0);
}

static DWORD check_guest_wait(HANDLE signal, DWORD n, const HANDLE *objects, BOOL all, DWORD ms)
{
    DWORD got;
    if (s_serial && t_ser >= 0) {
        s64 due = ms == INFINITE ? SERIAL_NEVER : ser_now() + (s64)ms * (VIRT_HZ / 1000u);
        for (got = WAIT_TIMEOUT;;) {
            if (signal) got = SignalObjectAndWait(signal, *objects, 0, FALSE), signal = NULL;
            else if (objects) got = n == 1 ? WaitForSingleObject(*objects, 0) : WaitForMultipleObjects(n, objects, all, 0);
            if (got != WAIT_TIMEOUT) break;
            if (!ms) {   /* a poll answers at once; Sleep(0) gives the turn away */
                if (!objects) serial_switch(0, 0);
                break;
            }
            if (ser_now() >= due) break;
            serial_switch(1, due);
        }
        s_ser_fails = 0;
    } else if (ms != INFINITE) got = check_wait(signal, n, objects, all, ms);
    else if (signal) got = SignalObjectAndWait(signal, *objects, INFINITE, FALSE);
    else got = n == 1 ? WaitForSingleObject(*objects, INFINITE) : WaitForMultipleObjects(n, objects, all, INFINITE);
    if (s_trace_frames && xb_frame_number() <= s_trace_frames)
        port_log("wtrace %08x.%u f%u ms%lu n%lu -> %lx\n", t_ser > 0 ? 0xFFFF0000u | (u32)t_ser : ws_me(),
                 t_trace >= 0 && t_trace < 64 ? s_trace[t_trace].nth : 99u, xb_frame_number(), ms, objects ? n : 0, got);
    return got;
}

/* xb_check_tick, at each tick end on a check run. */
static void check_trace_tick(void)
{
    static int hash = -1;
    u32 frame = xb_frame_number();
    if (hash < 0) hash = getenv("XB_STATE_HASH") && !strcmp(getenv("XB_STATE_HASH"), "1");
    if (hash) port_log("state hash %u %016llx\n", frame, xb_image_hash());
    {   /* XB_STATE_DUMP=F: the image's bytes at tick F into state_F.bin, to find which words two runs disagree on */
        const char *d = getenv("XB_STATE_DUMP");
        if (d && (u32)atoi(d) == frame) {
            char path[64];
            sprintf_s(path, sizeof path, "state_%u.bin", frame);
            xb_image_dump(path);
        }
    }
    if (s_trace_frames && frame <= s_trace_frames) {
        char line[2048];
        int at = sprintf_s(line, sizeof line, "ctrace %u", frame);
        LONG n = s_trace_n < 64 ? s_trace_n : 64;
        for (LONG i = 0; i < n && at > 0 && at < (int)sizeof line - 40; i++)
            at += sprintf_s(line + at, sizeof line - at, " %08x.%u:%lld", s_trace[i].label, s_trace[i].nth, (long long)s_trace[i].calls);
        port_log("%s\n", line);
    }
    if (s_serial && frame % 300u == 0)
        port_log("serial: frame %u, %llu turns, %llu time jumps, %d slots\n", frame, s_ser_turns, s_ser_jumps, s_ser_n);
}
