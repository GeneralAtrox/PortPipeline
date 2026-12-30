/* Calls between translated functions: tc_call / tc_callf find the target in gen/tables.c (one slot per word of the text
 * range, so a call is one load), run its thunk or its host role, and keep the last call's r3, r4 and f1 for tc_lastr and
 * friends. A target the table lacks stops the run (missing_function) with the call stack and the last calls.
 *
 * Nearest existing: targets/xbox360_ppc/port/runtime/xb_call.c (the same job for the Xbox 360 kit, with guest threads,
 * imports and C++ exceptions); this one has one guest thread and no imports. */
#include "gc_rewind_internal.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "gc.h"
#include "gc_direct_call.h"
#include "gc_hook.h"
#include "gc_inline_mem.h"
#include "base.h"
#include "perf.h"

u32 gc_sp;
f64 gc_rf1;
f64 gc_rf2;
static u32 s_lo, s_words;
static u32 *s_slot; /* one-based function indices, zero for an absent entry */
u32 gc_last_r3, gc_last_r4;
f64 gc_last_f1, gc_last_f2;
volatile u64 gc_calls;
u32 gc_poll_bias;

u32 gc_poll_phase(void) { return ((u32)gc_calls + gc_poll_bias) & 511u; }
void gc_poll_skip(u32 n) { gc_poll_bias = (gc_poll_bias + n) & 511u; }
u32 gc_stack[GC_STACK_N];
volatile long gc_depth;
u32 gc_ring[GC_RING_N];
u8 gc_fn_touched[GC_FN_MAX], gc_fn_traced[GC_FN_MAX];
volatile u32 gc_ring_at;
/* GC_CALL_WATCH=ADDR[,ADDR..] (hex, up to 8): each call logs its frame, r3..r6, f1..f3 and its result, up to
 * GC_CALL_WATCH_N times (200); GC_CALL_WATCH_DUMP=N also logs N words at r3 after the call (a matrix it filled;
 * *N: at the word r3 points to);
 * GC_CALL_WATCH_FROM=FRAME starts at that frame */
static u32 s_cw[8], s_ncw, s_cw_left = 200u, s_cw_dump, s_cw_deref, s_cw_from;

static void watch_init(void)
{
    const char *w = getenv("GC_CALL_WATCH"), *n = getenv("GC_CALL_WATCH_N"), *d = getenv("GC_CALL_WATCH_DUMP"),
               *fr = getenv("GC_CALL_WATCH_FROM");
    for (char *e; w && *w && s_ncw < 8u; w = *e ? e + 1 : e) s_cw[s_ncw++] = (u32)strtoul(w, &e, 16);
    if (n) s_cw_left = (u32)atoi(n);
    if (d) s_cw_deref = *d == '*', s_cw_dump = (u32)atoi(d + s_cw_deref);
    if (fr) s_cw_from = (u32)atoi(fr);
}

static int watched(u32 t)
{
    for (u32 i = 0; i < s_ncw; i++)
        if (s_cw[i] == t) return s_cw_left > 0 && gc_frame_number() >= s_cw_from;
    return 0;
}

static void watch_log(u32 t, const TcArgs *a, const GcRet *o)
{
    char line[600];
    int n;
    u32 at = s_cw_deref && a->r[0] >> 31 && gc_ram(a->r[0], 4) ? rd32(a->r[0]) : a->r[0];
    if (!(at >> 31) || !gc_ram(at, 4u * s_cw_dump)) at = 0x80000000u; /* not a pointer: the dump shows low memory */
    if (!o) {
        for (u32 i = 0; s_cw_deref && i < s_cw_dump && i < 32u; i++) port_log("  in %08x: %08x\n", at + 4u * i, rd32(at + 4u * i));
        port_log("call %08x frame %u depth %ld: r3 %08x r4 %08x r5 %08x r6 %08x f1 %g f2 %g f3 %g\n", t, gc_frame_number(),
                 (long)gc_depth, a->r[0], a->r[1], a->r[2], a->r[3], a->f[0], a->f[1], a->f[2]);
        return;
    }
    s_cw_left--;
    n = sprintf_s(line, sizeof line, "  ret %08x: kind %u r3 %08x f1 %g", t, o->kind, o->r3, o->f1);
    for (u32 i = 0; i < s_cw_dump && i < 32u && n < 500; i++) {
        u32 w = rd32(at + 4u * i);
        f32 f;
        memcpy(&f, &w, 4);
        n += sprintf_s(line + n, sizeof line - n, " %g", (double)f);
    }
    port_log("%s\n", line);
}

int gc_call_init(void)
{
    u32 lo = 0xFFFFFFFFu, hi = 0;
    for (unsigned i = 0; i < gc_fn_count; i++) {
        if (gc_fn_table[i].addr < lo) lo = gc_fn_table[i].addr;
        if (gc_fn_table[i].addr > hi) hi = gc_fn_table[i].addr;
    }
    if (!gc_fn_count || hi < lo) return 0;
    s_lo = lo;
    s_words = (hi - lo) / 4u + 1u;
    s_slot = (u32 *)calloc(s_words, sizeof *s_slot);
    gc_fn_hooked = (u16 *)calloc(gc_fn_count, sizeof *gc_fn_hooked);
    if (!gc_fn_hooked || !s_slot || gc_fn_count > GC_FN_MAX) return 0;
    watch_init();
    for (unsigned i = 0; i < gc_fn_count; i++) {
        s_slot[(gc_fn_table[i].addr - lo) / 4u] = i + 1u;
        for (u32 k = 0; k < s_ncw; k++) if (s_cw[k] == gc_fn_table[i].addr) gc_fn_traced[i] |= GC_TRACE_WATCH;
    }
    return 1;
}

static u32 find(u32 t)
{
    u32 k;
    if (t - 0xC0000000u < GC_MEM1_SIZE) t -= 0x40000000u; /* the uncached view of the same code */
    k = (t - s_lo) / 4u;
    return (t & 3u) == 0 && t >= s_lo && k < s_words ? s_slot[k] : 0u;
}

void gc_too_deep(u32 target)
{
    gc_stop("deep_recursion", "the call depth passed 20000", target);
    abort();
}

static __forceinline int call_start(u32 index, u32 target)
{
    u64 calls;
    u32 at = gc_ring_at + 1u;
    int w = s_ncw && watched(target);
    gc_ring[at % GC_RING_N] = target;
    gc_ring_at = at;
    if (index == UINT32_MAX) gc_stop("missing_function", "a call target the tables lack", target);
    calls = gc_calls + 1u;
    gc_calls = calls;
    if (!(((u32)calls + gc_poll_bias) & 511u) || gc_irq_ready) gc_irq_poll(); /* a call is where an interrupt is taken */
    gc_call_push(index, target);
    return w;
}

static __forceinline int call_enter(u32 index, u32 target, const TcArgs *a, GcRet *o)
{
    int w = call_start(index, target);
    o->kind = 0;
    /* r3, r4 and f1 as the callee found them: what a caller reads after a callee that leaves them (a void one, or
     * MusyX's hwTransAddr, a bare blr that returns its r3) unless its own calls or its result replace them */
    gc_last_r3 = a->r[0], gc_last_r4 = a->r[1], gc_last_f1 = a->f[0];
    if (w) watch_log(target, a, NULL);
    gc_rf2 = a->f[1]; /* f2 as the callee found it, unless the body hands back its own (tc_xrf(2u, f2)) */
    gc_in_r12 = a->r12[0]; /* read by the callee at entry (tc_inr(12u)) before any call of its own */
    if (gc_hook_count && gc_fn_hooked[index]) w |= gc_hook_enter(index, target, a, o);
    return w;
}

/* Repeating SDK status probes mask and restore interrupts around reads.
 * A run of identical translated calls alone can also be a decoder. */
u32 gc_status_period(u32 *key, u64 *limit, int *block)
{
    u32 at = gc_ring_at;
    if (s_ncw || gc_hook_count || gc_mem_watch_word != 1u) return 0;
    for (u32 p = 1; p <= 16; p++) {
        u32 i = p, off = 0, restore = 0, clocks = 0;
        while (i < GC_RING_N && gc_ring[(at - i) % GC_RING_N] == gc_ring[(at - i + p) % GC_RING_N]) i++;
        if (i != GC_RING_N) continue;
        *key = gc_ring[at % GC_RING_N];
        *block = 1;
        if (p == 1) {
            /* lwz r3,offset(r13); blr. A small-data getter, not just
             * an arbitrary function that happens to repeat. */
            u32 pc = *key;
            return pc - 0x80000000u <= GC_MEM1_SIZE - 8u &&
                   rd32(pc) >> 16 == 0x806du && rd32(pc + 4u) == 0x4e800020u;
        }
        for (i = 0; i < p; i++) {
            u32 slot = find(gc_ring[(at - i) % GC_RING_N]);
            if (!slot) return 0;
            switch (gc_fn_table[slot - 1].role) {
            case GC_ROLE_IRQ_OFF: off++; break;
            case GC_ROLE_IRQ_RESTORE: restore++; break;
            case GC_ROLE_TB64:
                if (++clocks > 1 || !gc_clock_bucket(limit, p)) return 0;
                break;
            case GC_ROLE_NONE: case GC_ROLE_U64: break;
            default: return 0;
            }
        }
        /* A nested probe can restore different interrupt states. Sample
         * those over the full polling cadence unless bounded by a timer. */
        *block = off > 1 && !clocks;
        return off && off == restore ? p : 0;
    }
    return 0;
}

/* Require the entire recent call history to repeat a short period. */
int gc_call_repeating(void)
{
    u32 at = gc_ring_at;
    for (u32 period = 1; period <= 8; period++) {
        u32 i = period;
        while (i < GC_RING_N && gc_ring[(at - i) % GC_RING_N] == gc_ring[(at - i + period) % GC_RING_N]) i++;
        if (i == GC_RING_N) return 1;
    }
    return 0;
}

/* The whole ring is one leaf, "lwz r3,offset(r13); blr" (VIGetRetraceCount): only an interrupt can end the wait. */
int gc_call_getter_loop(void)
{
    u32 pc = gc_ring[gc_ring_at % GC_RING_N];
    for (u32 i = 0; i < GC_RING_N; i++) if (gc_ring[i] != pc) return 0;
    return pc - 0x80000000u <= GC_MEM1_SIZE - 8u && rd32(pc) >> 16 == 0x806du && rd32(pc + 4u) == 0x4e800020u;
}

u32 gc_caller(void)
{
    LONG d = gc_depth;
    return d >= 2 && (u32)d <= GC_STACK_N ? gc_stack[d - 2] : 0;
}

static __forceinline void call_leave(u32 target, const TcArgs *a, const GcRet *o, int w)
{
    if (w & 1) watch_log(target, a, o);
    gc_call_pop(o);
}

static __forceinline void call(u32 target, const TcArgs *a, GcRet *o)
{
    u32 slot = find(target);
    if (!slot && gc_rel_section_count) slot = find(gc_rel_entry(target));
    int w = call_enter(slot - 1u, target, a, o); /* zero wraps to the missing-function sentinel */
    const GcFn *f = &gc_fn_table[slot - 1u];
    if (!(w & GC_ENTER_HANDLED)) {
        if (f->role) gc_role(f, a, o);
        else f->fn(a, o);
    }
    call_leave(target, a, o, w);
}

u32 gc_in_r12;

u32 tc_call(u32 target, const TcArgs *args)
{
    GcRet o;
    call(target, args, &o);
    return gc_last_r3;
}

f64 tc_callf(u32 target, const TcArgs *args)
{
    GcRet o;
    call(target, args, &o);
    return gc_last_f1;
}

u32 gc_call_depth(void) { return (u32)gc_depth; }
void gc_call_depth_set(u32 depth) { gc_depth = (LONG)depth; }
u64 gc_call_count(void) { return (u64)gc_calls; }

/* The sampler holds the game thread. Reuse the diagnostic stack without
 * instrumenting any guest calls. Keep the innermost available entries. */
static struct { u32 start, size; } s_text[7];

void gc_perf_dol(u32 section, u32 start, u32 size)
{
    s_text[section].start = start;
    s_text[section].size = size;
}

static u32 gc_perf_stack_copy(u32 *out, u32 max)
{
    u32 end = (u32)gc_depth;
    if (end > GC_STACK_N) end = GC_STACK_N;
    u32 n = end < max ? end : max;
    memcpy(out, gc_stack + end - n, n * sizeof *out);
    return n;
}

static int gc_perf_section(void)
{
    u32 d = (u32)gc_depth;
    if (!d || d > GC_STACK_N) return 0;
    u32 pc = gc_stack[d - 1u];
    if (pc - 0xc0000000u < GC_MEM1_SIZE) pc -= 0x40000000u;
    for (int i = 0; i < 7; ++i)
        if (pc - s_text[i].start < s_text[i].size) return i + 1;
    return 8;
}

void gc_perf_init(void)
{
    static const char *const names[] = {"host", "DOL.text0", "DOL.text1", "DOL.text2", "DOL.text3",
                                        "DOL.text4", "DOL.text5", "DOL.text6", "other guest"};
    perf_stack_source(gc_perf_stack_copy);
    perf_sections(gc_perf_section, names, (int)_countof(names));
}

void gc_trace_dump(void)
{
    LONG d = gc_depth;
    u32 at = gc_ring_at;
    char line[1024];
    int n = 0;
    n += sprintf_s(line + n, sizeof line - n, "call stack (%ld deep, innermost last):", d);
    for (LONG i = d > 24 ? d - 24 : 0; i < d && i < (LONG)GC_STACK_N && n < 900; i++) n += sprintf_s(line + n, sizeof line - n, " %08x", gc_stack[i]);
    port_log("%s\n", line);
    n = sprintf_s(line, sizeof line, "last calls (oldest first):");
    for (u32 i = 0; i < 32u && n < 900; i++) n += sprintf_s(line + n, sizeof line - n, " %08x", gc_ring[(at - 31u + i) % GC_RING_N]);
    port_log("%s\n", line);
}

void gc_call_report(void)
{
    FILE *f = NULL;
    char p[600];
    unsigned roles = 0, touched = 0;
    for (unsigned i = 0; i < gc_fn_count; i++) roles += gc_fn_table[i].role != 0, touched += gc_fn_touched[i];
    port_log("touched %u of %u functions (%u translated, %u host roles); calls %lld\n", touched, gc_fn_count, gc_fn_count - roles,
             roles, (long long)gc_calls);
    sprintf_s(p, sizeof p, "%s.touched", port_log_path());
    if (!fopen_s(&f, p, "w") && f) {
        for (unsigned i = 0; i < gc_fn_count; i++)
            if (gc_fn_touched[i]) fprintf(f, "%08x%s\n", gc_fn_table[i].addr, gc_fn_table[i].fn ? "" : " role");
        fclose(f);
    }
}

void gc_state_call(GcState *s)
{
    GC_FIELD(gc_sp); GC_FIELD(gc_rf1); GC_FIELD(gc_rf2); GC_FIELD(gc_in_r12); GC_FIELD(gc_last_r3);
    GC_FIELD(gc_last_r4); GC_FIELD(gc_last_f1); GC_FIELD(gc_last_f2); GC_FIELD(gc_calls); GC_FIELD(gc_poll_bias); GC_FIELD(gc_depth);
    GC_FIELD(gc_stack); GC_FIELD(gc_ring); GC_FIELD(gc_ring_at);
}
