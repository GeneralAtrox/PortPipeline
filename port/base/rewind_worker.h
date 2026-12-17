/* Included once by rewind.c. One producer (game safe points), one reusable
 * slot. While busy the worker owns both the staging buffer and the ring.
 * Never hold the queue lock during compression, eviction or guest capture. */
static SRWLOCK queue_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE changed = CONDITION_VARIABLE_INIT;
enum WorkerPhase { RW_IDLE, RW_CAPTURING, RW_PACKING, RW_STOPPING };
static struct {
    HANDLE thread;
    enum WorkerPhase phase;
    Checkpoint pending;
    SaveStateStage stage;
} worker;

static void history_enter(void)
{
    AcquireSRWLockExclusive(&queue_lock);
    while (worker.phase != RW_IDLE) SleepConditionVariableSRW(&changed, &queue_lock, INFINITE, 0);
}

static void history_leave(void) { ReleaseSRWLockExclusive(&queue_lock); }

static void worker_drain(void)
{
    history_enter();
    history_leave();
}

/* Normal ticks never wait on the ring, even during a large eviction. */
static u32 latest_vb(void)
{
    AcquireSRWLockShared(&queue_lock);
    u32 vb = worker.phase != RW_IDLE ? worker.pending.vb : count ? history[count-1].vb : 0;
    ReleaseSRWLockShared(&queue_lock);
    return vb;
}

static int worker_busy(void)
{
    AcquireSRWLockShared(&queue_lock);
    int busy = worker.phase != RW_IDLE;
    ReleaseSRWLockShared(&queue_lock);
    return busy;
}

static void commit_point(Checkpoint p)
{
    size_t limit = rewind_window_budget(rewind_seconds());
    if (p.bytes > limit) {
        save_state_free((SaveStateIn *)p.token);
        return;
    }
    while (count == _countof(history) || retained > limit - p.bytes) make_room(p.vb);
    retained += p.bytes;
    history[count++] = p;
}

static DWORD WINAPI rewind_worker(void *arg)
{
    (void)arg;
    AcquireSRWLockExclusive(&queue_lock);
    for (;;) {
        while (worker.phase != RW_PACKING && worker.phase != RW_STOPPING)
            SleepConditionVariableSRW(&changed, &queue_lock, INFINITE, 0);
        if (worker.phase == RW_STOPPING) break;
        Checkpoint p = worker.pending;
        history_leave();

        p.token = save_state_rewind_pack(&worker.stage, &p.bytes);
        thin_history(p.vb, port_console.tick_hz ? port_console.tick_hz : 60u);
        if (p.token) commit_point(p);

        AcquireSRWLockExclusive(&queue_lock);
        worker.phase = RW_IDLE;
        WakeAllConditionVariable(&changed);
    }
    history_leave();
    return 0;
}

static void worker_submit(u32 vb)
{
    AcquireSRWLockExclusive(&queue_lock);
    if (worker.phase != RW_IDLE) {
        history_leave();
        return;
    }
    if (!worker.thread) {
        worker.thread = CreateThread(NULL, 0, rewind_worker, NULL, 0, NULL);
        if (!worker.thread) {
            history_leave();
            return;
        }
    }
    worker.pending.vb = vb;
    worker.phase = RW_CAPTURING;
    history_leave();

    int ok = save_state_rewind_capture(&worker.stage);
    if (ok) session_cursor(&worker.pending.cursor);
    AcquireSRWLockExclusive(&queue_lock);
    worker.phase = ok ? RW_PACKING : RW_IDLE;
    WakeAllConditionVariable(&changed);
    history_leave();
}

static void worker_stop(void)
{
    history_enter();
    if (!worker.thread) {
        history_leave();
        return;
    }
    worker.phase = RW_STOPPING;
    WakeAllConditionVariable(&changed);
    history_leave();
    WaitForSingleObject(worker.thread, INFINITE);
    CloseHandle(worker.thread);
    free(worker.stage.data);
    AcquireSRWLockExclusive(&queue_lock);
    memset(&worker, 0, sizeof worker);
    WakeAllConditionVariable(&changed);
    history_leave();
}
