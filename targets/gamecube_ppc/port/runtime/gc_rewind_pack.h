/* Included once by gc_rewind.c. The page diff of a capture, off the game's thread: while the guest is stopped the game
 * thread copies the written pages into a slab, and the worker then compares them with the rolling mirror, keeps what
 * the changed ones held before (the undo link) and brings the mirror up to date.
 * While busy, the worker owns the slab, the mirror and the result. The ring stays the game thread's: it takes the
 * result in (settle, gc_rewind.c) before anything else reads the mirror. The lock is never held during the work.
 *
 * Nearest existing: port/base/rewind_worker.h, whose worker owns base's own ring of packed save states. */
static SRWLOCK pack_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE pack_changed = CONDITION_VARIABLE_INIT;
static struct {
    HANDLE thread;
    int busy, stop;
    u8 *slab;
    u32 staged;
    u16 page[PAGES], changed[PAGES];
    /* The result: the undo link of the slot captured last */
    u32 pages;
    u16 *index;
    u8 *delta;
    int failed;
    double ms;
} pack;

static double ms_since(const LARGE_INTEGER *begin)
{
    LARGE_INTEGER end, freq;
    QueryPerformanceCounter(&end);
    QueryPerformanceFrequency(&freq);
    return 1000.0 * (double)(end.QuadPart - begin->QuadPart) / (double)freq.QuadPart;
}

/* Write watch reports stores even when the final bytes did not
 * change. Only distinct page contents belong in the undo chain. */
static void pack_pages(void)
{
    LARGE_INTEGER begin;
    u32 n = 0;
    QueryPerformanceCounter(&begin);
    for (u32 i = 0; i < pack.staged; ++i)
        if (memcmp(pack.slab + (size_t)i * PAGE_BYTES, s_shadow + (size_t)pack.page[i] * PAGE_BYTES, PAGE_BYTES))
            pack.changed[n++] = (u16)i;
    pack.pages = n;
    if (n) {
        pack.index = malloc(sizeof *pack.index * n);
        pack.delta = malloc((size_t)n * PAGE_BYTES);
        pack.failed = !pack.index || !pack.delta;
    }
    for (u32 i = 0; i < n && !pack.failed; ++i) {
        u8 *mirror = s_shadow + (size_t)pack.page[pack.changed[i]] * PAGE_BYTES;
        pack.index[i] = pack.page[pack.changed[i]];
        memcpy(pack.delta + (size_t)i * PAGE_BYTES, mirror, PAGE_BYTES);
        memcpy(mirror, pack.slab + (size_t)pack.changed[i] * PAGE_BYTES, PAGE_BYTES);
    }
    pack.ms = ms_since(&begin);
}

static DWORD WINAPI pack_worker(void *arg)
{
    (void)arg;
    AcquireSRWLockExclusive(&pack_lock);
    for (;;) {
        while (!pack.busy && !pack.stop) SleepConditionVariableSRW(&pack_changed, &pack_lock, INFINITE, 0);
        if (!pack.busy) break; /* a stop waits for the work in hand */
        ReleaseSRWLockExclusive(&pack_lock);
        pack_pages();
        AcquireSRWLockExclusive(&pack_lock);
        pack.busy = 0;
        WakeAllConditionVariable(&pack_changed);
    }
    ReleaseSRWLockExclusive(&pack_lock);
    return 0;
}

static int pack_busy(void)
{
    AcquireSRWLockShared(&pack_lock);
    int busy = pack.busy;
    ReleaseSRWLockShared(&pack_lock);
    return busy;
}

static void pack_drain(void)
{
    AcquireSRWLockExclusive(&pack_lock);
    while (pack.busy) SleepConditionVariableSRW(&pack_changed, &pack_lock, INFINITE, 0);
    ReleaseSRWLockExclusive(&pack_lock);
}

/* The result of a slot that is being thrown away */
static void pack_abandon(void)
{
    pack_drain();
    free(pack.index);
    free(pack.delta);
    pack.index = NULL, pack.delta = NULL;
    pack.pages = 0, pack.failed = 0;
}

/* With the guest stopped and the worker idle: the written pages into the slab, each with its number */
static int pack_stage(void *const *dirty, u32 n)
{
    if (!pack.slab && !(pack.slab = VirtualAlloc(NULL, RAM, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE))) return 0;
    for (u32 i = 0; i < n; ++i) {
        pack.page[i] = (u16)(page_offset(dirty[i]) / PAGE_BYTES);
        memcpy(pack.slab + (size_t)i * PAGE_BYTES, dirty[i], PAGE_BYTES);
    }
    pack.staged = n;
    return 1;
}

static void pack_submit(void)
{
    if (!pack.thread) pack.thread = CreateThread(NULL, 0, pack_worker, NULL, 0, NULL);
    if (!pack.thread) {
        pack_pages(); /* no thread to be had: here, as before there was one */
        return;
    }
    AcquireSRWLockExclusive(&pack_lock);
    pack.busy = 1;
    WakeAllConditionVariable(&pack_changed);
    ReleaseSRWLockExclusive(&pack_lock);
}

static void pack_stop(void)
{
    pack_abandon();
    if (pack.thread) {
        AcquireSRWLockExclusive(&pack_lock);
        pack.stop = 1;
        WakeAllConditionVariable(&pack_changed);
        ReleaseSRWLockExclusive(&pack_lock);
        WaitForSingleObject(pack.thread, INFINITE);
        CloseHandle(pack.thread);
    }
    if (pack.slab) VirtualFree(pack.slab, 0, MEM_RELEASE);
    pack.thread = NULL, pack.slab = NULL;
    pack.stop = 0;
}
