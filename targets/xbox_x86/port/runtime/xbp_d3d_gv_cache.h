/* A miss runs on the worker, including the first disk read. Until publication, draw through the usual CPU path.
 * The readback variant uses its own key because it returns the unmodified fog coordinate. */
#define GV_SHADERS 1024u
typedef struct GvShader {
    u64 key;
    char *src;
    volatile LONG state; /* 0 queued, 1 ready, -1 failed */
    ID3D11VertexShader *vs;
    void *readback;
    u32 bytes;
    struct GvShader *next;
} GvShader;

static GvShader s_gvs[GV_SHADERS];
static u32 s_gvs_n;
static SRWLOCK s_gvs_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE s_gvs_wake = CONDITION_VARIABLE_INIT;
static GvShader *s_gvq, *s_gvq_tail;
static int s_gv_debug;

static DWORD WINAPI gv_worker(LPVOID unused)
{
    (void)unused;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        AcquireSRWLockExclusive(&s_gvs_lock);
        while (!s_gvq) SleepConditionVariableSRW(&s_gvs_wake, &s_gvs_lock, INFINITE, 0);
        GvShader *e = s_gvq;
        s_gvq = e->next;
        if (!s_gvq) s_gvq_tail = NULL;
        ReleaseSRWLockExclusive(&s_gvs_lock);
        int ok = shader_make(e->src, "vs_gv", "vs_5_0", &e->vs, s_gv_debug ? &e->readback : NULL, &e->bytes);
        free(e->src);
        e->src = NULL;
        InterlockedExchange(&e->state, ok ? 1 : -1);
    }
}

static int gv_cache_start(void)
{
    s_gv_debug = gv_check_on();
    HANDLE t = CreateThread(NULL, 0, gv_worker, NULL, 0, NULL);
    if (!t) return 0;
    CloseHandle(t);
    return 1;
}

static GvShader *gv_cache_request(char *src, size_t n)
{
    u64 key = shader_key(src, n, "vs_gv", "vs_5_0", s_gv_debug);
    GvShader *e = NULL;
    AcquireSRWLockExclusive(&s_gvs_lock);
    for (u32 i = 0; i < s_gvs_n && !e; i++)
        if (s_gvs[i].key == key) e = &s_gvs[i];
    if (!e && s_gvs_n < GV_SHADERS) {
        e = &s_gvs[s_gvs_n++];
        e->key = key;
        e->src = src;
        src = NULL;
        if (s_gvq_tail) s_gvq_tail->next = e;
        else s_gvq = e;
        s_gvq_tail = e;
        WakeConditionVariable(&s_gvs_wake);
    }
    ReleaseSRWLockExclusive(&s_gvs_lock);
    free(src);
    return e;
}
