/* Native x87 answers (xbp_nx.h): the end of an answer, its roll-back, the measured choice between the native and the
 * translated path, the check build's both-paths compare and the counts. Built only when gen_xbox_x86.py --native-lib
 * or --native-x87 is on or check. Library routines are whole functions (xbp_native_lib.py); regions are stretches of
 * the game's own functions (xbp_native_x87.py, xbp_nxr.h). */
#include <stdio.h>
#include <stdlib.h>
#include "xbp.h"
#include "base.h"
#include "xbp_nx.h"
#include "xbp_nxr.h"

u64 xbp_ticks_get(void);
void xbp_ticks_set(u64 v);
int xbp_nx_mode = -1, xbp_nxr_mode = -1;
extern void (*xbp_nx_report_hook)(void);
static XbpNxStat *s_list;
static const char *const s_why[NX_REASONS] = {"ok", "fcw", "stack", "operand", "hostflag", "ticks", "memory",
                                              "log_full", "range", "c1", "hostmode"};

void xbp_nx_abort(Nx *x)
{
    nx_undo(x);
    if (_mm_getcsr() & 0x1fu) _mm_setcsr(x->csr);
    if (!x->bad) x->bad = NX_HOSTFLAG;
}

int xbp_nx_end(Nx *x, XbCpu *c)
{
    if (x->bad) return 0;
    u32 csr = _mm_getcsr();
    if (csr & 0x1fu) return nx_fail(x, NX_HOSTFLAG), 0;
    u32 fsw = nx_fsw_at(x, csr);
    if (x->bad) return 0;
    /* Most regions touch one or two slots. Even a popped slot keeps
     * its value, so walk the write mask, not the live stack. */
    for (u32 mask = x->written & 255u; mask; mask &= mask - 1u) {
        unsigned long k;
        _BitScanForward(&k, mask);
        c->st[k] = nx_to80(x->r[k]);
    }
    c->ftop = x->top;
    c->fempty = x->empty;
    c->fsw = fsw;
    if (x->ticks) xbp_ticks_add(x->ticks);
    return 1;
}

static u32 median(const u32 *v, u32 n)
{
    u32 t[NX_CAL];
    memcpy(t, v, n * sizeof *v);
    for (u32 i = 1; i < n; i++)
        for (u32 j = i; j && t[j - 1] > t[j]; j--) {
            u32 s = t[j];
            t[j] = t[j - 1], t[j - 1] = s;
        }
    return t[n / 2];
}

/* The measured rule: the first NX_CAL calls of each path are timed, alternating; the faster median is kept. Both
 * paths leave the same state (the check build proves it), so the choice changes speed only. */
void xbp_nx_time(XbpNxStat *s, u32 path, u64 cycles)
{
    if (s->pick != NX_PICK_MEASURE || s->ncal[path] >= NX_CAL) return;
    s->cyc[path][s->ncal[path]++] = cycles > 0xffffffffu ? 0xffffffffu : (u32)cycles;
    if (s->ncal[0] == NX_CAL && s->ncal[1] == NX_CAL)
        s->pick = median(s->cyc[0], NX_CAL) < median(s->cyc[1], NX_CAL) ? NX_PICK_NATIVE : NX_PICK_TX;
}

static void report(void)
{
    char *path = NULL;
    _dupenv_s(&path, NULL, "XBP_NX_REPORT");
    u64 calls = 0, native = 0, checked = 0;
    u32 n = 0, picked[3] = {0};
    for (XbpNxStat *s = s_list; s; s = s->next) {
        calls += s->calls, native += s->native, checked += s->checked, n++;
        picked[s->pick < 3u ? s->pick : 0]++;
    }
    port_log("native x87: library mode %d, regions mode %d, %u routines or regions entered, %llu entries, %llu answered "
             "natively, %llu checked; kept native %u, kept translated %u, still measuring %u\n", xbp_nx_mode,
             xbp_nxr_mode, n, (unsigned long long)calls, (unsigned long long)native, (unsigned long long)checked,
             picked[NX_PICK_NATIVE], picked[NX_PICK_TX], picked[NX_PICK_MEASURE]);
    FILE *f = NULL;
    if (path && *path) fopen_s(&f, path, "w");
    free(path);
    if (!f) return;
    fprintf(f, "native x87: library mode %d, regions mode %d\n"
               "addr     calls native checked pick cyc_native cyc_translated fallback-reasons name\n",
            xbp_nx_mode, xbp_nxr_mode);
    for (XbpNxStat *s = s_list; s; s = s->next) {
        u32 done = s->ncal[0] == NX_CAL && s->ncal[1] == NX_CAL;
        fprintf(f, "%08x %llu %llu %llu %s %u %u", s->addr, (unsigned long long)s->calls, (unsigned long long)s->native,
                (unsigned long long)s->checked, s->pick == NX_PICK_NATIVE ? "native" : s->pick == NX_PICK_TX ? "tx" : "-",
                done ? median(s->cyc[0], NX_CAL) : 0u, done ? median(s->cyc[1], NX_CAL) : 0u);
        for (u32 i = 1; i < NX_REASONS; i++)
            if (s->why[i]) fprintf(f, " %s=%llu", s_why[i], (unsigned long long)s->why[i]);
        fprintf(f, " %s\n", s->name);
    }
    fclose(f);
}

static int mode_of(const char *env, int fallback)
{
    char *m = NULL;
    _dupenv_s(&m, NULL, env);
    if (m && !strcmp(m, "off")) fallback = 0;
    if (m && !strcmp(m, "on")) fallback = 1;
    if (m && !strcmp(m, "check")) fallback = 2;
    if (m && !strcmp(m, "native")) fallback = 3;
    free(m);
    return fallback;
}

void xbp_nx_init(int fallback)
{
    xbp_nx_mode = mode_of("XBP_NATIVE_LIB", fallback);
    xbp_nx_report_hook = report;
}

void xbp_nx_link(XbpNxStat *s)
{
    s->linked = 1;
    s->next = s_list;
    s_list = s;
}

/* The fields of XbCpu a routine can change, compared one by one (XbF80 has padding). */
static const char *cpu_diff(const XbCpu *a, const XbCpu *b, u32 *at)
{
    const u32 *ra = &a->eax, *rb = &b->eax;
    for (u32 i = 0; i < 15u; i++) /* eax..edi, cf..of, df */
        if (ra[i] != rb[i]) return *at = i, "register or flag (index in XbCpu order)";
    if (a->mxcsr != b->mxcsr || memcmp(a->xmm, b->xmm, sizeof a->xmm) || a->fs_base != b->fs_base)
        return *at = 0, "sse or fs";
    for (u32 k = 0; k < 8u; k++)
        if (a->st[k].sig != b->st[k].sig || (a->st[k].se & 0xffffu) != (b->st[k].se & 0xffffu))
            return *at = k, "x87 physical register";
    if (a->fcw != b->fcw) return *at = a->fcw, "fcw";
    if (a->fsw != b->fsw) return *at = a->fsw ^ b->fsw, "fsw (bits that differ)";
    if (a->ftop != b->ftop) return *at = a->ftop, "ftop";
    if (a->fempty != b->fempty) return *at = a->fempty ^ b->fempty, "fempty (bits that differ)";
    if (a->irq_disabled != b->irq_disabled || a->eflags_id != b->eflags_id) return *at = 0, "eflags if/id";
    return NULL;
}

#define NX_WIN 1024u /* the stack window compared: 768 bytes below the entry esp, 256 above */

static int window(u32 lo, u8 *out)
{
    for (u32 a = lo; a < lo + NX_WIN; a += 4u)
        if (!nx_span(a, 4u)) return 0;
    for (u32 a = lo; a < lo + NX_WIN; a += 4u) memcpy(out + (a - lo), nx_host(a), 4);
    return 1;
}

static __declspec(noreturn) void differ(XbpNxStat *s, const char *what, u32 at)
{
    static char detail[256];
    snprintf(detail, sizeof detail, "native answer of %08x %s differs from its translation: %s 0x%x", s->addr,
             s->name, what, at);
    fprintf(stderr, "%s\n", detail);
    report();
    xbp_stop("native_lib_check", detail, s->addr);
}

/* What the native path left, kept while the translation runs from the same state (check mode; one at a time). */
static struct {
    XbCpu in, out;
    u64 t0, dn;
    u32 lo, n, have, exit;
    NxUndo log[NX_LOG];
    u32 vals[NX_LOG];
    u8 win_nx[NX_WIN], win_tx[NX_WIN];
} K;

static void keep_native(Nx *x, const XbCpu *now)
{
    K.out = *now, K.dn = xbp_ticks_get() - K.t0, K.n = x->n;
    for (u32 i = 0; i < K.n; i++) {
        K.log[i] = x->log[i], K.vals[i] = 0;
        memcpy(&K.vals[i], nx_host(x->log[i].a), x->log[i].w);
    }
    K.have = window(K.lo, K.win_nx);
    nx_undo(x);
    xbp_ticks_set(K.t0);
}

static void compare_tx(XbpNxStat *s, const XbCpu *now)
{
    u32 at;
    const char *what = cpu_diff(now, &K.out, &at);
    if (what) differ(s, what, at);
    if (xbp_ticks_get() - K.t0 != K.dn) differ(s, "tick count", (u32)(xbp_ticks_get() - K.t0));
    for (u32 i = 0; i < K.n; i++) {
        u32 v = 0;
        if (nx_span(K.log[i].a, K.log[i].w)) memcpy(&v, nx_host(K.log[i].a), K.log[i].w);
        if (v != K.vals[i]) differ(s, "guest write at", K.log[i].a);
    }
    if (K.have && window(K.lo, K.win_tx))
        for (u32 i = 0; i < NX_WIN; i++)
            if (K.win_nx[i] != K.win_tx[i]) differ(s, "stack byte at", K.lo + i);
}

/* A library routine, both paths on every call: the native answer, its result kept and rolled back, then the
 * translated body from the same state, then every caller-visible thing compared. Stops on the first difference. */
void xbp_nx_check(XbCpu *c, XbpNxStat *s, Nx *x, XbpNxFn nx, void (*tx)(XbCpu *c))
{
    K.in = *c, K.t0 = xbp_ticks_get(), K.lo = c->esp - 768u;
    if (!nx(c, s, x)) {
        tx(c);
        return;
    }
    s->checked++;
    keep_native(x, c);
    *c = K.in;
    tx(c);
    compare_tx(s, c);
}

/* A library routine's call while its path is not chosen yet: off, check, always native, or one timed call. */
void xbp_nx_slow(XbCpu *c, XbpNxStat *s, Nx *x, XbpNxFn nx, void (*tx)(XbCpu *c), int fallback)
{
    if (xbp_nx_mode < 0) xbp_nx_init(fallback);
    if (!s->linked) xbp_nx_link(s);
    if (xbp_nx_mode == 2) {
        xbp_nx_check(c, s, x, nx, tx);
        return;
    }
    if (xbp_nx_mode != 1) s->pick = xbp_nx_mode == 3 ? NX_PICK_NATIVE : NX_PICK_TX;
    if (s->pick == NX_PICK_TX) {
        tx(c);
        return;
    }
    u32 path = s->pick == NX_PICK_NATIVE ? 0u : s->ncal[0] <= s->ncal[1] ? 0u : 1u;
    u64 t = __rdtsc();
    if (path == 1 || !nx(c, s, x)) tx(c);
    xbp_nx_time(s, path, __rdtsc() - t);
}

/* Regions (xbp_nxr.h): the entry while a region's path is not chosen yet. */
u32 xbp_nxr_slow(XbpNxStat *s, u64 *t, int fallback)
{
    if (xbp_nxr_mode < 0) {
        xbp_nxr_mode = mode_of("XBP_NATIVE_X87", fallback);
        xbp_nx_report_hook = report;
    }
    if (!s->linked) xbp_nx_link(s);
    s->calls++;
    if (xbp_nxr_mode == 2) return NXR_CHECK;
    if (xbp_nxr_mode != 1) s->pick = xbp_nxr_mode == 3 ? NX_PICK_NATIVE : NX_PICK_TX;
    if (s->pick != NX_PICK_MEASURE) return s->pick == NX_PICK_NATIVE ? NXR_NATIVE : NXR_TX;
    *t = __rdtsc();
    return s->ncal[0] <= s->ncal[1] ? NXR_NATIVE_TIMED : NXR_TX_TIMED;
}

void xbp_nxr_check_in(const XbCpu *c, const NxRegs *regs)
{
    K.in = *c, K.t0 = xbp_ticks_get(), K.lo = regs->esp - 768u;
}

/* The native path reached exit `exit`: keep its result and put back the entry state but the registers (the caller's
 * XB_LOAD does those). */
void xbp_nxr_check_native(XbpNxStat *s, u32 exit, XbCpu *c, Nx *x, const NxRegs *regs)
{
    XbCpu now = *c;
    s->checked++;
    memcpy(&now.eax, &regs->eax, 15u * sizeof(u32));
    K.exit = exit;
    keep_native(x, &now);
    *c = K.in;
}

void xbp_nxr_check_tx(XbpNxStat *s, u32 exit, const XbCpu *c, const NxRegs *regs)
{
    XbCpu now = *c;
    memcpy(&now.eax, &regs->eax, 15u * sizeof(u32));
    if (exit != K.exit) differ(s, "region exit (native exit number)", K.exit);
    compare_tx(s, &now);
}
