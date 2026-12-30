/* Included once by frame_diag.c. One worker copies each shown frame out of its mapped staging texture, then packs it
 * into the history. Frames are finished in the order they were handed over and none is skipped: when FRAME_JOBS are in
 * flight the game thread waits. While any is, the worker owns the history; readers call worker_drain first.
 * It never touches the device context or gfx_lock, so the game may wait for it while holding that lock.
 * Nearest existing: rewind_worker.h - it packs one checkpoint a second and skips a request while it is busy. */
#define FRAME_JOBS 4 /* not an enum: MSVC 14.44 refuses to compare constants of two enums (C5287), cast or not */
typedef char frame_jobs_fit[(FRAME_JOBS < FRAME_STAGES && FRAME_JOBS < RECENT) ? 1 : -1];
typedef struct FrameJob {
    Sample *sample;     /* its slot is reused RECENT frames later, long after the job */
    const u8 *pixels;   /* the mapped staging texture; NULL: the sample has its pixels already */
    u32 pitch, hz, span_ms;
    int keep;           /* 0: only the recent ring wants it (the history is held) */
} FrameJob;
static struct {
    SRWLOCK lock;
    CONDITION_VARIABLE changed;
    HANDLE thread;
    FrameJob jobs[FRAME_JOBS];
    u32 posted, copied, finished; /* running counts, compared by difference */
    u32 mapped, unmapped;         /* staging textures copied from, and those handed back to the display */
    int stopping;
} worker = {.lock = SRWLOCK_INIT, .changed = CONDITION_VARIABLE_INIT};

static void job_copy(const FrameJob *j)
{
    for (u32 y = 0; j->pixels && y < THUMB_H; ++y)
        memcpy(j->sample->rgba + y * THUMB_W, j->pixels + (size_t)y * j->pitch, THUMB_W * 4);
}

static void job_store(const FrameJob *j)
{
    if (j->keep) store(&j->sample->meta, j->sample->rgba, j->hz, j->span_ms);
}

static DWORD WINAPI frame_worker(void *arg)
{
    (void)arg;
    AcquireSRWLockExclusive(&worker.lock);
    for (;;) {
        while (worker.finished == worker.posted && !worker.stopping)
            SleepConditionVariableSRW(&worker.changed, &worker.lock, INFINITE, 0);
        if (worker.finished == worker.posted) break;
        FrameJob j = worker.jobs[worker.finished % FRAME_JOBS];
        ReleaseSRWLockExclusive(&worker.lock);
        job_copy(&j);
        AcquireSRWLockExclusive(&worker.lock);
        ++worker.copied;
        worker.mapped += j.pixels != NULL;
        WakeAllConditionVariable(&worker.changed);
        ReleaseSRWLockExclusive(&worker.lock);
        job_store(&j);
        AcquireSRWLockExclusive(&worker.lock);
        ++worker.finished;
        WakeAllConditionVariable(&worker.changed);
    }
    ReleaseSRWLockExclusive(&worker.lock);
    return 0;
}

static void worker_wait(const u32 *count, u32 behind)
{
    AcquireSRWLockExclusive(&worker.lock);
    while (worker.posted - *count > behind) SleepConditionVariableSRW(&worker.changed, &worker.lock, INFINITE, 0);
    ReleaseSRWLockExclusive(&worker.lock);
}

static void worker_drain(void) { worker_wait(&worker.finished, 0); }
static void worker_copies(void) { worker_wait(&worker.copied, 0); } /* the recent ring is whole */

/* Staging textures the worker has finished reading since the last call. The caller unmaps them, oldest first. */
static unsigned worker_unmap(int wait)
{
    AcquireSRWLockExclusive(&worker.lock);
    while (wait && worker.mapped == worker.unmapped && worker.copied != worker.posted)
        SleepConditionVariableSRW(&worker.changed, &worker.lock, INFINITE, 0);
    unsigned n = worker.mapped - worker.unmapped;
    worker.unmapped = worker.mapped;
    ReleaseSRWLockExclusive(&worker.lock);
    return n;
}

static void worker_post(FrameJob j)
{
    if (!worker.thread) worker.thread = CreateThread(NULL, 0, frame_worker, NULL, 0, NULL);
    if (!worker.thread) { /* no thread to be had: the game's does the work, as it always did */
        job_copy(&j);
        job_store(&j);
        worker.mapped += j.pixels != NULL;
        return;
    }
    AcquireSRWLockExclusive(&worker.lock);
    while (worker.posted - worker.finished == FRAME_JOBS)
        SleepConditionVariableSRW(&worker.changed, &worker.lock, INFINITE, 0);
    worker.jobs[worker.posted++ % FRAME_JOBS] = j;
    WakeAllConditionVariable(&worker.changed);
    ReleaseSRWLockExclusive(&worker.lock);
}

/* What was handed over is finished first. */
static void worker_stop(void)
{
    if (!worker.thread) return;
    AcquireSRWLockExclusive(&worker.lock);
    worker.stopping = 1;
    WakeAllConditionVariable(&worker.changed);
    ReleaseSRWLockExclusive(&worker.lock);
    WaitForSingleObject(worker.thread, INFINITE);
    CloseHandle(worker.thread);
    worker.thread = NULL;
    worker.stopping = 0;
}
