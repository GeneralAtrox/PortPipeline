/* Guest call lookup, thread stacks and tracing. Included by xb_call.c for the current call state. */
/* XB_ARGLOG=target@caller (hex, bring-up): calls of target with that caller among the three innermost frames (no @: every call). The first 8 go in the
 * log; the last 8 are kept and shown with a stop's last calls (xb_trace_dump): the arguments a faulting direct call got, which nothing else records */
typedef struct { u32 tid, frame, r[6], w3[8], w4[8], up[3]; } ArgRec;
static ArgRec s_argring[8];
static volatile LONG s_argring_n;
static u32 s_arglog_t = ~0u, s_arglog_c;

static void arglog_line(const char *head, long n, const ArgRec *a)
{
    port_log("%scall %ld of %08x (frame %u, thread %u, from %08x %08x %08x): r3..r8 %08x %08x %08x %08x %08x %08x; at r3 %08x %08x %08x %08x %08x %08x %08x %08x; at r4 %08x %08x %08x %08x %08x %08x %08x %08x\n",
             head, n, s_arglog_t, a->frame, a->tid, a->up[0], a->up[1], a->up[2], a->r[0], a->r[1], a->r[2], a->r[3], a->r[4], a->r[5],
             a->w3[0], a->w3[1], a->w3[2], a->w3[3], a->w3[4], a->w3[5], a->w3[6], a->w3[7], a->w4[0], a->w4[1], a->w4[2], a->w4[3], a->w4[4], a->w4[5], a->w4[6], a->w4[7]);
}

static void arglog_report(void)
{
    long n = s_argring_n, i;
    if (!n) return;
    port_log("arglog: %ld calls of %08x from %08x; the last %ld, oldest first:\n", n, s_arglog_t, s_arglog_c, n < 8 ? n : 8L);
    for (i = n < 8 ? 0 : n - 8; i < n; i++) arglog_line("arglog kept ", i, &s_argring[i & 7]);
}

static const XbFn *find_fn(u32 a)
{
    unsigned lo = 0, hi = xb_fn_count;
    while (lo < hi) {
        unsigned m = (lo + hi) >> 1;
        if (xb_fn_table[m].addr < a) lo = m + 1;
        else hi = m;
    }
    return lo < xb_fn_count && xb_fn_table[lo].addr == a ? &xb_fn_table[lo] : NULL;
}

/* The generated table and replacement ranges are immutable. Remember only
 * translations reached after the range check. An import, a replaced entry
 * or a hash collision always takes the normal lookup path. */
static const XbFn *resolve_scan(u32 target, unsigned *boundary)
{
#ifdef XB_CACHE_TRANSLATED
    static __declspec(thread) const XbFn *cache[4096];
    unsigned slot = ((target >> 2) ^ (target >> 14)) & 4095u;
    const XbFn *hit = cache[slot];
    if (hit && hit->addr == target) return hit;
#endif
    for (unsigned i = 0; i < xb_boundary_count; i++) {
        if (target >= xb_boundary[i].lo && target < xb_boundary[i].hi) {
            *boundary = i;
            return NULL;
        }
    }
    const XbFn *fn = find_fn(target);
#ifdef XB_CACHE_TRANSLATED
    if (fn) cache[slot] = fn;
#endif
    return fn;
}

#include "xb_call_table.h"

#define DYN_BASE 0x7FFD0000u   /* dynamic import addresses: 16 bytes apart, never mapped */
static XbImp s_dyn[256];
static unsigned s_dyn_n;

u32 xb_dyn_import(const char *lib, unsigned ord)
{
    unsigned l, i;
    for (l = 0; l < xb_lib_count && strcmp(xb_lib_name[l], lib); l++) {}
    if (l == xb_lib_count) return 0;
    for (i = 0; i < s_dyn_n; i++)
        if (s_dyn[i].lib == l && s_dyn[i].ord == ord) return DYN_BASE + 16 * i;
    if (s_dyn_n == 256) xb_stop("out_of_memory", "dynamic imports", ord);
    s_dyn[s_dyn_n].thunk = DYN_BASE + 16 * s_dyn_n;
    s_dyn[s_dyn_n].lib = (u16)l;
    s_dyn[s_dyn_n].ord = (u16)ord;
    return DYN_BASE + 16 * s_dyn_n++;
}

static const XbImp *find_imp(u32 a)
{
    if (a >= DYN_BASE && a < DYN_BASE + 16 * s_dyn_n && !(a & 15)) return &s_dyn[(a - DYN_BASE) >> 4];
    unsigned lo = 0, hi = xb_imp_count;
    while (lo < hi) {
        unsigned m = (lo + hi) >> 1;
        if (xb_imp_table[m].thunk < a) lo = m + 1;
        else hi = m;
    }
    return lo < xb_imp_count && xb_imp_table[lo].thunk == a ? &xb_imp_table[lo] : NULL;
}

const char *xb_export_name(const char *lib, unsigned ord)
{
    unsigned i;
    for (i = 0; i < xb_name_count; i++)
        if (xb_name_table[i].ord == ord && !strcmp(xb_name_table[i].lib, lib)) return xb_name_table[i].name;
    return "?";
}

unsigned xb_touched(void) { return s_touched_n; }

/* The translated function at table index i, when the run called it (0 otherwise): the list a judged-or-not count is made from. */
u32 xb_touched_addr(unsigned i) { return s_touched && s_touched[i] ? xb_fn_table[i].addr : 0; }

/* Every guest thread's stack, so a run the watchdog ends says where each thread was (a hang has no stop of its own). The entries point into
 * each thread's own storage (__declspec(thread)), which Windows frees when the thread ends: a thread that ends (returns, or ExTerminateThread's
 * ExitThread) clears its entry from a fiber-local slot's callback, which runs on its way out before that storage goes, under the lock the dump
 * holds while it reads, so a dump never reads a thread that has gone (it crashed in xb_threads_dump with an access violation). A critical
 * section, not an SRW lock: during process exit Windows hands over one a killed thread held. Entries stay in place (a profiler numbers threads by
 * their slot); an ended thread's id reads 0 */
static struct { const u32 *stack; const u32 (*arg)[3]; const unsigned *depth; unsigned long id; const u64 *calls; } s_threads[64];
static volatile long s_thread_n;
static CRITICAL_SECTION s_threads_cs;
static INIT_ONCE s_threads_once = INIT_ONCE_STATIC_INIT;
static DWORD s_threads_fls = FLS_OUT_OF_INDEXES;

static void WINAPI thread_gone(void *slot)
{
    long k = (long)(UINT_PTR)slot - 1;
    EnterCriticalSection(&s_threads_cs);
    if (k >= 0 && k < 64) {
        for (int c = 0; s_threads[k].calls && c < CALL_KINDS; c++) s_calls_gone[c] += (LONG64)s_threads[k].calls[c];
        s_threads[k].stack = NULL, s_threads[k].arg = NULL, s_threads[k].depth = NULL, s_threads[k].calls = NULL;
    }
    LeaveCriticalSection(&s_threads_cs);
}

static BOOL CALLBACK threads_init(PINIT_ONCE once, void *unused, void **ctx)
{
    (void)once, (void)unused, (void)ctx;
    InitializeCriticalSection(&s_threads_cs);
    s_threads_fls = FlsAlloc(thread_gone);
    return TRUE;
}

static void calls_report(void);

/* This thread joins the list (its first guest call) */
static void thread_listed(void)
{
    long k;
    InitOnceExecuteOnce(&s_threads_once, threads_init, NULL, NULL);
    EnterCriticalSection(&s_threads_cs);
    k = s_thread_n;
    s_thread_n = k + 1;
    if (k < 64) {
        s_threads[k].stack = s_stack, s_threads[k].arg = s_stack_arg, s_threads[k].depth = &s_depth, s_threads[k].id = GetCurrentThreadId();
        s_threads[k].calls = s_calls;
        if (s_threads_fls != FLS_OUT_OF_INDEXES) FlsSetValue(s_threads_fls, (void *)(UINT_PTR)(k + 1));
    }
    LeaveCriticalSection(&s_threads_cs);
    s_listed = 1;
    if (g_perf_on) { /* the Core's sampler (base/perf.h) reads this stack */
        perf_kit_report(calls_report);
        perf_thread_stack(s_stack, &s_depth, 255u), perf_thread(PERF_ANY);
    }
}

/* At exit with --perf-sample: each guest thread's calls through tc_call while sampled (perf.py's thread split divides them by
 * the frames of that stretch). The entry names the thread: the guest function at the bottom of its stack */
static void calls_report(void)
{
    long k, n = s_thread_n < 64 ? s_thread_n : 64;
    EnterCriticalSection(&s_threads_cs);
    for (k = 0; k < n; k++)
        if (s_threads[k].calls && s_threads[k].stack)
            port_log("perf: calls host thread %lu entry %08x: %llu translated, %llu imports, %llu library entries\n", s_threads[k].id,
                     *s_threads[k].depth ? s_threads[k].stack[0] : 0u, s_threads[k].calls[CALL_FN], s_threads[k].calls[CALL_IMP],
                     s_threads[k].calls[CALL_LIB]);
    port_log("perf: calls ended threads: %lld translated, %lld imports, %lld library entries\n", s_calls_gone[CALL_FN],
             s_calls_gone[CALL_IMP], s_calls_gone[CALL_LIB]);
    LeaveCriticalSection(&s_threads_cs), xb_prof_calls_report();
}

void xb_threads_dump(void)
{
    long k, n;
    unsigned i, d;
    InitOnceExecuteOnce(&s_threads_once, threads_init, NULL, NULL);
    EnterCriticalSection(&s_threads_cs);
    n = s_thread_n < 64 ? s_thread_n : 64;
    for (k = 0; k < n; k++) {
        if (!s_threads[k].stack) { port_log("guest thread %lu has ended\n", s_threads[k].id); continue; }
        d = *s_threads[k].depth;
        port_log("guest thread %lu stack (innermost first):", s_threads[k].id);
        for (i = 0; i < d && i < 24; i++) port_log(" %08x", s_threads[k].stack[(d - 1 - i) & 255]);
        port_log(";");   /* r3 r4 r5 of the innermost calls: what a wait waits on */
        for (i = 0; i < d && i < 4; i++) {
            const u32 *g = s_threads[k].arg[(d - 1 - i) & 255];
            port_log(" [%08x %08x %08x]", g[0], g[1], g[2]);
        }
        port_log("\n");
    }
    LeaveCriticalSection(&s_threads_cs);
}

/* The host thread ids of the guest threads, for XB_DATABP to arm them all (0 for one that has ended: OpenThread refuses it) */
unsigned xb_thread_ids(unsigned long *out, unsigned max)
{
    long k, n;
    InitOnceExecuteOnce(&s_threads_once, threads_init, NULL, NULL);
    EnterCriticalSection(&s_threads_cs);
    n = s_thread_n < (long)max ? s_thread_n : (long)max;
    if (n > 64) n = 64;
    for (k = 0; k < n; k++) out[k] = s_threads[k].stack ? s_threads[k].id : 0;
    LeaveCriticalSection(&s_threads_cs);
    return (unsigned)n;
}
/* end of the thread list */

/* The function `up` calls out from this thread's innermost one (0 the innermost), or 0: the frame log names a library call's caller by it */
u32 xb_caller(unsigned up) { return up < s_depth ? s_stack[(s_depth - 1 - up) & 255] : 0; }

/* This thread's innermost calls into buf, for a log line */
void xb_stack_line(char *buf, unsigned size)
{
    unsigned i, at = 0;
    buf[0] = 0;
    for (i = 0; i < s_depth && i < 12 && at + 10 < size; i++) at += (unsigned)sprintf_s(buf + at, size - at, " %08x", s_stack[(s_depth - 1 - i) & 255]);
}

#include "xb_retail_stack.h"

void xb_trace_dump(void)
{
    unsigned i, n = s_trace_n < 32 ? s_trace_n : 32;
    port_log("last calls (oldest first):");
    for (i = 0; i < n; i++) port_log(" %08x", s_trace[(s_trace_n - n + i) & 31]);
    port_log("\n");
    port_log("first calls:");
    for (i = 0; i < s_touched_n && i < 48; i++) port_log(" %08x", s_first[i]);
    port_log("\n");
    arglog_report();
#if defined(XB_D3D_STATES_2417) && XB_D3D_STATES_2417 == 0x826e4538u
    retail_stack();
#endif
    port_log("call stack (innermost first):");
    for (i = 0; i < s_depth && i < 40; i++) port_log(" %08x", s_stack[(s_depth - 1 - i) & 255]);
    port_log("\n");
    port_log("call stack arguments r3 r4 r5 (innermost first):");
    for (i = 0; i < s_depth && i < 12; i++) {
        const u32 *g = s_stack_arg[(s_depth - 1 - i) & 255];
        port_log(" [%08x: %08x %08x %08x]", s_stack[(s_depth - 1 - i) & 255], g[0], g[1], g[2]);
    }
    port_log("\n");
    if (s_depth) {   /* the objects the innermost call was given (r3, then r4): a fault on a pointer read from one shows what overwrote it (text where pointers were) */
        const u32 *g = s_stack_arg[(s_depth - 1) & 255];
        unsigned k;
        for (k = 0; k < 2 && !(k && (g[1] & ~15u) == (g[0] & ~15u)); k++) {
            u32 at = (g[k] & ~15u) - 0x40u, j, b;
            MEMORY_BASIC_INFORMATION m;
            if (at < 0xFFFF0000u && VirtualQuery(tc_base + at, &m, sizeof m) && m.State == MEM_COMMIT && (u8 *)m.BaseAddress + m.RegionSize >= tc_base + at + 0x140u)
                for (j = 0; j < 0x140u; j += 32) {
                    char text[33];
                    port_log("memory %08x:", at + j);
                    for (b = 0; b < 32; b += 4) port_log(" %08x", rd32(at + j + b));
                    for (b = 0; b < 32; b++) { u8 c = rd8(at + j + b); text[b] = c >= 32 && c < 127 ? (char)c : '.'; }
                    text[32] = 0;
                    port_log("  %s\n", text);
                }
            xb_file_reads_over(at, at + 0x140u);
        }
    }
    xb_scan_fill(0);   /* the game's known fill word, if its xb_game.h names one */
}

/* XB_TRACE=821b9b58,82266010 logs the arguments and result of calls to those functions (a diagnostic; unset it is one test) */
static u32 s_watch[16];
static unsigned s_watch_n;
static int s_watch_init;

static void watch_init(void)
{
    const char *e = getenv("XB_TRACE");
    s_watch_init = 1;
    while (e && *e && s_watch_n < 16) {
        char *end;
        s_watch[s_watch_n++] = (u32)strtoul(e, &end, 16);
        e = *end == ',' ? end + 1 : NULL;
    }
}

/* XB_TRACE_AT=n[,n...]: XB_TRACE's lines only in the frames n after the scene marker's latest start (xb_mark_frame), at most 6000 lines; unset, every frame */
static int trace_now(void)
{
    static int nat = -1;
    static unsigned at[8];
    static volatile LONG lines;
    unsigned i, m = xb_mark_frame(), f = xb_frame_number();
    if (nat < 0) {
        const char *e = getenv("XB_TRACE_AT");
        nat = 0;
        while (e && *e && nat < 8) {
            char *end;
            at[nat++] = (unsigned)strtoul(e, &end, 10);
            e = *end == ',' ? end + 1 : NULL;
        }
        if (!getenv("XB_TRACE_AT")) nat = -2;
    }
    if (nat == -2) return 1;
    if (m == ~0u) return 0;
    for (i = 0; i < (unsigned)nat; i++)
        if (f == m + at[i]) return InterlockedIncrement(&lines) <= 6000;
    return 0;
}

static int watched(u32 a)
{
    unsigned i;
    if (!s_watch_init) watch_init();
    for (i = 0; i < s_watch_n; i++) if (s_watch[i] == a) return trace_now();
    return 0;
}

/* With XB_SAMPLE, how often each import was called and what it last returned, so a sample says which kernel or XAM answer a waiting screen keeps asking for */
static volatile LONG *s_imp_calls;
static LONG *s_imp_shown;
static u64 *s_imp_last;

void xb_import_counts_start(void)
{
    s_imp_shown = (LONG *)calloc(xb_imp_count, sizeof *s_imp_shown);
    s_imp_last = (u64 *)calloc(xb_imp_count, sizeof *s_imp_last);
    s_imp_calls = (volatile LONG *)calloc(xb_imp_count, sizeof *s_imp_calls);
}

void xb_import_counts_since(void)
{
    unsigned k;
    if (!s_imp_calls) return;
    port_log("imports since the last sample:");
    for (k = 0; k < xb_imp_count; k++) {
        LONG n = s_imp_calls[k];
        if (n == s_imp_shown[k]) continue;
        port_log(" %s %ld (-> %llx);", xb_export_name(xb_lib_name[xb_imp_table[k].lib], xb_imp_table[k].ord), n - s_imp_shown[k], s_imp_last[k]);
        s_imp_shown[k] = n;
    }
    port_log("\n");
}
