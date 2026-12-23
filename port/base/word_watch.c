/* The word write watch (rate_census.h has the options): which host code writes a set of guest words. Off by default.
 *
 * From --word-watch-from, the 4 KB host pages holding the watched words are made read-only. A write to such a page
 * faults; a vectored handler (added first) notes the writing instruction if it touched a watched word, opens the page,
 * single-steps that one instruction, then closes the page again. Each (word, writer) pair is logged the first time it
 * is seen, with the frame and the new value, and once more with its count when the watch ends (--word-watch-for
 * frames later), when every page is opened again. Writers are given as offsets in the running module ("rva"), which
 * the module's linker map names (tools/rate_census.py writers): in a translated kit that is the guest function.
 *
 * Limits: while one thread single-steps an opened page, another thread's write to it is not seen; a write made by the
 * operating system into a watched page (a file read straight into guest memory) fails instead of faulting, so pick
 * words away from I/O buffers; every write to a watched page costs a fault, so a page shared with a stack is slow.
 *
 * Nearest existing: targets/xbox360_ppc/port/runtime/xb_mem.c XB_DATABP - one word per run by debug register, 360
 * only; this one takes 64 words in a run and needs only a guest-to-host address map from the console. */
#include <stdlib.h>
#include <string.h>
#include "base.h"
#include "rate_census.h"
#ifdef _WIN32
#include <windows.h>

#define WW_WORDS 64u
#define WW_HITS 512u

typedef struct WwHit {
    u32 word, count, frame, value, logged;
    u64 rva;
} WwHit;

int word_watch_on;
static u32 s_word[WW_WORDS], s_n, s_from, s_for = 600u, s_end;
static u8 *s_word_host[WW_WORDS];
static WordWatchHost s_resolve;
static WwHit s_hit[WW_HITS];
static volatile LONG s_hit_n, s_lock, s_lost;
static int s_armed, s_over;
static u64 s_module;
static __declspec(thread) u8 *t_page;
static __declspec(thread) int t_word = -1;
static __declspec(thread) u64 t_rva;
static volatile u32 s_frame;

int word_watch_option(const char *arg, const char *value)
{
    if (!value) return 0;
    if (!strcmp(arg, "--word-watch")) {
        const char *p = value;
        while (*p && s_n < WW_WORDS) {
            char *end;
            u32 a = (u32)strtoul(p, &end, 16);
            if (end == p) break;
            s_word[s_n++] = a & ~3u;
            p = *end == ',' ? end + 1 : end;
        }
        word_watch_on = s_n != 0;
    } else if (!strcmp(arg, "--word-watch-from")) s_from = (u32)strtoul(value, NULL, 0);
    else if (!strcmp(arg, "--word-watch-for")) s_for = (u32)strtoul(value, NULL, 0);
    else return 0;
    return 2;
}

void word_watch_resolver(WordWatchHost fn) { s_resolve = fn; }

static u8 *page_of(const void *p) { return (u8 *)((uintptr_t)p & ~(uintptr_t)4095u); }

static void note(int w, u64 rva)
{
    u32 v = *(volatile u32 *)s_word_host[w];
    while (InterlockedCompareExchange(&s_lock, 1, 0)) YieldProcessor();
    LONG i, n = s_hit_n;
    for (i = 0; i < n; i++)
        if (s_hit[i].word == (u32)w && s_hit[i].rva == rva) break;
    if (i == n) {
        if (n < (LONG)WW_HITS) s_hit[n].word = (u32)w, s_hit[n].rva = rva, s_hit[n].frame = s_frame, s_hit_n = n + 1;
        else i = -1, s_lost++;
    }
    if (i >= 0) s_hit[i].count++, s_hit[i].value = v;
    InterlockedExchange(&s_lock, 0);
}

static LONG CALLBACK on_exception(EXCEPTION_POINTERS *e)
{
    const EXCEPTION_RECORD *r = e->ExceptionRecord;
    DWORD old;
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && s_armed && r->NumberParameters >= 2 && r->ExceptionInformation[0] == 1) {
        u8 *a = (u8 *)r->ExceptionInformation[1], *pg = page_of(a);
        int mine = 0;
        t_word = -1;
        for (u32 i = 0; i < s_n; i++) {
            if (!s_word_host[i] || page_of(s_word_host[i]) != pg) continue;
            mine = 1;
            if (a + 8 > s_word_host[i] && a < s_word_host[i] + 4) t_word = (int)i; /* an 8-byte store may start 4 before */
        }
        if (!mine) return EXCEPTION_CONTINUE_SEARCH;
        t_rva = (u64)r->ExceptionAddress - s_module;
        VirtualProtect(pg, 4096, PAGE_READWRITE, &old);
        t_page = pg;
        e->ContextRecord->EFlags |= 0x100u;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (r->ExceptionCode == EXCEPTION_SINGLE_STEP && t_page) {
        if (t_word >= 0) note(t_word, t_rva);
        if (s_armed) VirtualProtect(t_page, 4096, PAGE_READONLY, &old);
        t_page = NULL, t_word = -1;
        e->ContextRecord->EFlags &= ~0x100u;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static void protect_all(DWORD prot)
{
    DWORD old;
    for (u32 i = 0; i < s_n; i++)
        if (s_word_host[i]) VirtualProtect(page_of(s_word_host[i]), 4096, prot, &old);
}

static void report(int final)
{
    LONG n = s_hit_n;
    for (LONG i = 0; i < n; i++) {
        WwHit *h = &s_hit[i];
        if (final)
            port_log("word watch: %08x written by rva %llx: %u writes, first at frame %u, last value %08x\n",
                     s_word[h->word], (unsigned long long)h->rva, h->count, h->frame, h->value);
        else if (!h->logged)
            port_log("word watch: %08x first written by rva %llx at frame %u, value %08x\n", s_word[h->word],
                     (unsigned long long)h->rva, h->frame, h->value);
        h->logged = 1;
    }
}

void word_watch_tick(u32 frame)
{
    s_frame = frame;
    if (!word_watch_on || s_over || !s_resolve) return;
    if (!s_armed) {
        if (frame < s_from) return;
        s_module = (u64)GetModuleHandleW(NULL);
        for (u32 i = 0; i < s_n; i++) s_word_host[i] = s_resolve(s_word[i]);
        AddVectoredExceptionHandler(1, on_exception);
        s_armed = 1, s_end = frame + s_for;
        protect_all(PAGE_READONLY);
        port_log("word watch: %u words armed at frame %u for %u frames (module base %llx)\n", s_n, frame, s_for,
                 (unsigned long long)s_module);
        return;
    }
    if ((frame & 63u) == 0u) report(0);
    if (frame < s_end) return;
    s_armed = 0, s_over = 1;
    protect_all(PAGE_READWRITE);
    report(1);
    port_log("word watch: ended at frame %u, %ld writer%s, %ld lost (table full)\n", frame, (long)s_hit_n,
             s_hit_n == 1 ? "" : "s", (long)s_lost);
}
#else
int word_watch_on;
int word_watch_option(const char *arg, const char *value) { (void)arg, (void)value; return 0; }
void word_watch_resolver(WordWatchHost fn) { (void)fn; }
void word_watch_tick(u32 frame) { (void)frame; }
#endif
