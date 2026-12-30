/* the sound thread */
enum { JOIN_FRAME, JOIN_RAM, JOIN_REG, JOIN_OTHER, JOIN_N };
#define LOG_FRAMES 600u
static HANDLE g_go, g_done;
static volatile LONG g_busy; /* a frame was started on the worker and not yet joined */
static int g_want = -1, g_broken;
static u32 g_job_n;
static LONGLONG g_job_t0;
static volatile LONGLONG g_job_ticks;
static u32 g_tw_frames, g_tw_step, g_tw_joins[JOIN_N], g_tw_held;
/* the SH-2's sound RAM writes while a frame runs on the worker, applied in order at the join */
typedef struct { u32 o, size, value; } HeldWrite;
#define HELD_MAX 65536u
static HeldWrite g_held[HELD_MAX];
static u32 g_held_n;
static LONGLONG g_tw_work, g_tw_work_max, g_tw_wait, g_tw_wait_max;

static int thread_wanted(void)
{
    if (g_want < 0) {
        char v[8];
        size_t len = 0;
#ifdef SAT_SOUND_THREAD
        g_want = 1;
#else
        g_want = 0;
#endif
        if (getenv_s(&len, v, sizeof v, "DP_SOUND_THREAD") == 0 && len > 1) g_want = v[0] == '1';
        if (g_want && g_work_on) {
            g_want = 0;
            port_log("scsp: sound thread off: the work counts need each frame's work in its own row\n");
        }
    }
    return g_want && !g_broken;
}

static DWORD WINAPI worker(void *arg)
{
    (void)arg;
    for (;;) {
        LARGE_INTEGER t;
        WaitForSingleObject(g_go, INFINITE);
        make_frame(g_job_n);
        QueryPerformanceCounter(&t);
        g_job_ticks = t.QuadPart - g_job_t0;
        SetEvent(g_done);
    }
}

static int start_thread(void)
{
    HANDLE h;
    g_go = CreateEventA(NULL, FALSE, FALSE, NULL);
    g_done = CreateEventA(NULL, TRUE, TRUE, NULL);
    if (!g_go || !g_done) return 0;
    h = CreateThread(NULL, 0, worker, NULL, CREATE_SUSPENDED, &g_worker_id);
    if (!h) return g_worker_id = 0, 0;
    { /* normal priority, kept off the core the game's thread is on (that processor and its SMT pair), which it prefers */
        DWORD_PTR proc = 0, sys = 0;
        DWORD cur = GetCurrentProcessorNumber();
        if (cur + 1u < 8u * sizeof(DWORD_PTR) && GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys)) {
            DWORD_PTR game = ((DWORD_PTR)1 << cur) | ((DWORD_PTR)1 << (cur ^ 1u)), rest = proc & ~game;
            if (rest) {
                SetThreadAffinityMask(h, rest);
                SetThreadIdealProcessor(GetCurrentThread(), cur);
                port_log("scsp: the sound thread keeps off processors %lu and %lu (the game's thread prefers %lu)\n", cur & ~1ul, cur | 1ul, cur);
            }
        }
    }
    ResumeThread(h);
    port_log("scsp: the frame's sound (the 68000 running the driver, the SCSP's timers and voices) runs on a worker thread; the game waits "
             "for it only where it reaches the sound side\n");
    return 1;
}

static void log_window(void)
{
    u32 joins = g_tw_joins[0] + g_tw_joins[1] + g_tw_joins[2] + g_tw_joins[3];
    port_log("scsp: sound thread, %u frames (%u in step): worker %.2f ms a frame (max %.2f), the game waited %.3f ms a frame (max %.2f); "
             "joins %u: %u at the next frame, %u on sound RAM, %u on the registers, %u other; %u sound RAM writes held to the join\n",
             g_tw_frames, g_tw_step, joins ? ms_of(g_tw_work) / joins : 0.0, ms_of(g_tw_work_max), ms_of(g_tw_wait) / g_tw_frames, ms_of(g_tw_wait_max),
             joins, g_tw_joins[JOIN_FRAME], g_tw_joins[JOIN_RAM], g_tw_joins[JOIN_REG], g_tw_joins[JOIN_OTHER], g_tw_held);
    g_tw_held = 0;
    g_tw_frames = g_tw_step = g_tw_joins[0] = g_tw_joins[1] = g_tw_joins[2] = g_tw_joins[3] = 0;
    g_tw_work = g_tw_work_max = g_tw_wait = g_tw_wait_max = 0;
}

/* the game's thread waits for the frame on the worker, then sends its samples out: every result as in step from here */
static void join(int why)
{
    LARGE_INTEGER a, b;
    LONGLONG w;
    if (!g_busy || on_worker()) return;
    QueryPerformanceCounter(&a);
    {
        int sec = sat_sec; /* the wait is the sound's time (perf.py segment) */
        sat_sec = SAT_SEC_AUDIO;
        WaitForSingleObject(g_done, INFINITE);
        sat_sec = sec;
    }
    for (u32 i = 0; i < g_held_n; i++) store_be(g_sram, g_held[i].o, g_held[i].size, g_held[i].value); /* after the frame, as in step */
    g_tw_held += g_held_n, g_held_n = 0;
    InterlockedExchange(&g_busy, 0);
    if (InterlockedExchange(&g_raise_late, 0)) {
        sat_scu_raise(6);
        g_broken = 1;
        port_log("scsp: vb %u: the driver set its sound request interrupt (MCIEB) on the worker: delivered at the join, a frame late; the rest of the run "
                 "runs its sound in step\n", sat_vblank_count());
    }
    sat_audio_push(g_out, g_job_n);
    QueryPerformanceCounter(&b);
    w = b.QuadPart - a.QuadPart;
    g_tw_wait += w, g_tw_wait_max = w > g_tw_wait_max ? w : g_tw_wait_max;
    g_tw_work += g_job_ticks, g_tw_work_max = g_job_ticks > g_tw_work_max ? g_job_ticks : g_tw_work_max;
    g_tw_joins[why]++;
    if (why != JOIN_FRAME) sat_perf_audio(w); /* the frame's own join is in the frame's time */
}

void sat_scsp_sync(void) { join(JOIN_OTHER); }

void sat_scsp_frame(void)
{
    static int started;
    LARGE_INTEGER t0, t1;
    u32 n, nominal;
    if (!g_freq.QuadPart) QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&t0);
    sat_sec = SAT_SEC_AUDIO;
    join(JOIN_FRAME);
    n = port_tick_samples(SAT_SCSP_RATE, sat_sys_hz(), &g_carry);
    nominal = n;
    if (!sat_sys_fast() && !sat_sys_virtual()) {
        /* On the real clock the sound follows the clock, not the game's frames: a frame that took longer than its 20 ms
         * is still followed by all the sound that time held, so a slow picture does not make the sound stutter. */
        LONGLONG at = sat_sys_now(); /* the machine's clock: under fast forward a blank still holds its 1/60 s of sound */
        if (g_last_at) {
            LONGLONG t = (at - g_last_at) * (LONGLONG)SAT_SCSP_RATE + g_rem;
            n = (u32)(t / g_freq.QuadPart);
            g_rem = t % g_freq.QuadPart;
        }
        g_last_at = at;
    }
    if (n > 2048) n = 2048;
    /* the 68000 runs this many samples' clocks, and the game waits on its driver (at boot): a recording keeps the count, and a
     * replay of a real-clock one takes it (base/session_events.c, CLOCK), so it stays in step on either clock */
    n = session_clock(0, n, nominal);
    if (n > 2048) n = 2048;
    sat_audio_snap(); /* the blank's fast forward and black screen state, for its samples whenever they go out */
    if (thread_wanted() && !started) started = start_thread() ? 1 : -1;
    if (thread_wanted() && started > 0 && !g_mcieb) {
        if (g_tw_frames >= LOG_FRAMES) log_window();
        g_tw_frames++;
        g_job_n = n;
        ResetEvent(g_done);
        InterlockedExchange(&g_busy, 1);
        g_job_t0 = t0.QuadPart;
        SetEvent(g_go);
    } else {
        if (started > 0) g_tw_frames++, g_tw_step++;
        make_frame(n);
        sat_audio_push(g_out, n);
    }
    QueryPerformanceCounter(&t1);
    sat_sec = SAT_SEC_GAME;
    sat_perf_audio(t1.QuadPart - t0.QuadPart);
}
