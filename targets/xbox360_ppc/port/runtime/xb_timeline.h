/* xb_imports.c (through xb_wait_stats.h), XB_WAIT_TRACE=<file>: a timeline of the frame's waits for finding its critical path. Every guest
 * kernel wait and contended critical section that ends by an object (xb_wait_stats.h's ws_waited) becomes a record: when it began and ended,
 * the host thread and its start routine, the thread that last set the object and when, and the processor it woke on. Each set is a record
 * too (the vertical blank interrupt's event among them), and the swap (frame count bumped, then the kit's tick end with its present and
 * pacing) are marks in the same list. At exit the
 * records go to <file> (48 bytes each, little endian) and <file>.txt has the counter's frequency and each processor's efficiency class, so a
 * reader can tell the signal-to-wake latency, the chain of waits behind each frame and whether a thread woke on an efficiency core. The list
 * holds the first 2^20 records after XB_WAIT_TRACE_FROM swaps (default 0). Off: one test of a flag per wait, signal and mark.
 * Nearest existing: XB_WAIT_STATS (sums per pair of threads every 100 frames), the base sampler (--perf-sample, where a busy thread is):
 * neither keeps the order of waits inside a frame nor when an object was set, which is what a critical path needs. */
#pragma once

typedef struct { LONG64 t0, t1, sig; u32 tid, me, sig_tid, sig_me, obj; unsigned short frame; unsigned char kind, cpu; } TlRec;
enum { TL_N = 1 << 20, TL_WAIT = 1, TL_CS = 2, TL_SIGNAL = 3, TL_SWAP = 4, TL_TICK_END = 7 };
static TlRec *s_tl;
static volatile LONG s_tl_n;
static const char *s_tl_path;
static unsigned s_tl_from;
static struct { LONG64 t; DWORD tid; } s_tl_sig[1024];   /* with s_ws_set: when and by which host thread each object was last set */

static BOOL CALLBACK tl_init(PINIT_ONCE once, PVOID p, PVOID *ctx)
{
    const char *e = getenv("XB_WAIT_TRACE"), *from = getenv("XB_WAIT_TRACE_FROM");
    (void)once, (void)p, (void)ctx;
    if (!e || !*e) return TRUE;
    s_tl_from = from ? (unsigned)atoi(from) : 0u;
    s_tl = (TlRec *)VirtualAlloc(NULL, TL_N * sizeof(TlRec), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (s_tl) s_tl_path = e;
    return TRUE;
}

static int tl_on(void)
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    static int known;
    if (!known) { InitOnceExecuteOnce(&once, tl_init, NULL, NULL); known = 1; }
    return s_tl != NULL;
}

static TlRec *tl_new(void)
{
    LONG k;
    if (!tl_on() || xb_frame_number() < s_tl_from || s_tl_n >= TL_N) return NULL;
    k = InterlockedIncrement(&s_tl_n) - 1;
    return k < TL_N ? &s_tl[k] : NULL;
}

static void tl_signal(unsigned slot, HANDLE h, u32 me)   /* also a record: the vertical blank's event set from its interrupt shows here */
{
    LARGE_INTEGER t;
    TlRec *r = tl_new();
    QueryPerformanceCounter(&t);
    s_tl_sig[slot].tid = GetCurrentThreadId(), s_tl_sig[slot].t = t.QuadPart;
    if (!r) return;
    memset(r, 0, sizeof *r);
    r->t0 = r->t1 = t.QuadPart, r->tid = GetCurrentThreadId(), r->me = me, r->obj = (u32)(ULONG_PTR)h;
    r->frame = (unsigned short)xb_frame_number(), r->kind = TL_SIGNAL, r->cpu = (unsigned char)GetCurrentProcessorNumber();
}

static void tl_wait(LONG64 t0, LONG64 t1, HANDLE h, unsigned slot, u32 me, u32 on, unsigned long owner_tid)
{
    TlRec *r = tl_new();
    if (!r) return;
    r->t0 = t0, r->t1 = t1, r->tid = GetCurrentThreadId(), r->me = me, r->sig_me = on, r->obj = (u32)(ULONG_PTR)h;
    r->sig = h ? s_tl_sig[slot].t : 0, r->sig_tid = h ? s_tl_sig[slot].tid : (u32)owner_tid;
    r->frame = (unsigned short)xb_frame_number(), r->kind = h ? TL_WAIT : TL_CS, r->cpu = (unsigned char)GetCurrentProcessorNumber();
}

void xb_tl_mark(int kind)
{
    LARGE_INTEGER t;
    TlRec *r = tl_new();
    if (!r) return;
    QueryPerformanceCounter(&t);
    memset(r, 0, sizeof *r);
    r->t0 = r->t1 = t.QuadPart, r->tid = GetCurrentThreadId(), r->frame = (unsigned short)xb_frame_number();
    r->kind = (unsigned char)kind, r->cpu = (unsigned char)GetCurrentProcessorNumber();
}

void xb_tl_dump(void)
{
    char side[300];
    FILE *o;
    LARGE_INTEGER f;
    LONG n = s_tl_n < TL_N ? s_tl_n : TL_N;
    if (!s_tl_path) return;
    QueryPerformanceFrequency(&f);
    if (!fopen_s(&o, s_tl_path, "wb") && o) { fwrite(s_tl, sizeof(TlRec), (size_t)n, o); fclose(o); }
    sprintf_s(side, sizeof side, "%s.txt", s_tl_path);
    if (fopen_s(&o, side, "w") || !o) return;
    fprintf(o, "freq %lld\nrecords %ld\n", (long long)f.QuadPart, (long)n);
    {   /* each logical processor's efficiency class: 0 the efficiency cores on a hybrid part */
        ULONG len = 0;
        GetSystemCpuSetInformation(NULL, 0, &len, GetCurrentProcess(), 0);
        unsigned char *buf = len ? (unsigned char *)malloc(len) : NULL;
        if (buf && GetSystemCpuSetInformation((PSYSTEM_CPU_SET_INFORMATION)buf, len, &len, GetCurrentProcess(), 0))
            for (ULONG at = 0; at < len; at += ((PSYSTEM_CPU_SET_INFORMATION)(buf + at))->Size) {
                PSYSTEM_CPU_SET_INFORMATION c = (PSYSTEM_CPU_SET_INFORMATION)(buf + at);
                fprintf(o, "cpu %u class %u\n", c->CpuSet.LogicalProcessorIndex, c->CpuSet.EfficiencyClass);
            }
        free(buf);
    }
    fclose(o);
}
