/* xb_imports.c (one translation unit with it): a check run in which the game stands still for a minute stops and says where.
 *
 * Progress is a guest call (check_safe_point counts them). A spin loop the check build does not cover makes none, and on a serial run it lets
 * no other thread make one: Viva Pinata's hung at frame 1,952 until its runner killed it, with no line that named the loop.
 * The report: the slot that holds the turn, its guest function (exact: a loop with no call runs in the innermost call on the stack, as direct
 * leaf edges are off in a check run), the host offset for xbox_run.map, each thread's guest stack, then STOP stall.
 * XB_STALL_SECONDS=N sets the time, 0 turns it off. Counted in one-second sleeps, so a laptop that slept is no stall. Play runs never start it. */
static DWORD WINAPI stall_watch(LPVOID p)
{
    static const char *const state[] = {"free", "held", "live", "done"};
    unsigned limit = (unsigned)(UINT_PTR)p, still = 0, last = 0;
    for (;;) {
        Sleep(1000);   /* not the tick: a watchdog */
        unsigned now = s_check_calls;
        if (now != last || !now || IsDebuggerPresent()) {   /* before the first guest call the kit is still loading */
            last = now, still = 0;
            continue;
        }
        if (++still < limit) continue;
        int slot = s_serial ? s_ser_holder : -1;
        DWORD tid = slot >= 0 ? s_ser[slot].tid : 0;
        u32 at = tid ? xb_thread_inner_of(tid) : 0;
        if (slot >= 0)
            port_log("stall: no guest call for %u s at frame %u; slot %d holds the turn: host thread %lu, guest function %08x, host offset %08x, "
                     "last gave its turn up on %08x\n", still, xb_frame_number(), slot, tid, at, xb_exe_offset(tid), s_spin_last);
        else
            port_log("stall: no guest call for %u s at frame %u, threads not in turns (XB_SERIAL off)\n", still, xb_frame_number());
        for (int i = 0; s_serial && i < s_ser_n && i < SER_MAX; i++)
            if (s_ser[i].state != SS_FREE)
                port_log("stall: slot %d %s host thread %lu, guest function %08x\n", i, state[s_ser[i].state], s_ser[i].tid,
                         xb_thread_inner_of(s_ser[i].tid));
        xb_threads_dump(), xb_cs_waits_dump();
        xb_stop("stall", "no guest thread made progress", at);
    }
}

static void stall_watch_begin(void)
{
    const char *e = getenv("XB_STALL_SECONDS");
    int seconds = e ? atoi(e) : 60;
    HANDLE h;
    if (seconds <= 0) return;
    h = CreateThread(NULL, 0, stall_watch, (LPVOID)(UINT_PTR)seconds, 0, NULL);
    if (h) CloseHandle(h);
}
