/* Private to sat_call.c. Diagnostics and CPU scheduling. */
#include "sat_call_find.h"

SatCpu *sat_cpu_cur(void) { return cur; }

/* A call with nothing to run for it ends the run (exit code 3), as port_stub.c's does on the Dreamcast, unless it is for
 * bring-up (--allow-stubs) or game.json "saturn" allow_stubs has the address: then it is logged once and returns 0. */
#ifndef SAT_ALLOW_STUBS
#define SAT_ALLOW_STUBS
#endif
static int g_allow_stubs;
void sat_stubs_allow(void) { g_allow_stubs = 1; }

static void stub_stop(u32 addr, const char *what)
{
    static const u32 allowed[] = {SAT_ALLOW_STUBS 0u};
    char end[64];
    if (!addr || g_allow_stubs) return; /* a null pointer is logged and returns 0, as before */
    for (int i = 0; allowed[i]; i++)
        if (allowed[i] == addr) return;
    snprintf(end, sizeof end, "%s: %08x", what, addr);
    port_log("%s\n", end);
    port_exit(end, 3);
}

static void stub_why(u32 addr, const char *why, const char *what)
{
    for (int i = 0; i < g_nstub; i++)
        if (g_stub_seen[i] == addr) return;
    if (g_nstub < kMaxStubs) g_stub_seen[g_nstub++] = addr;
    port_log("STUB #%d (%s): call to %08x has %s (returns 0); the guest holds %08x %08x %08x %08x there\n", g_nstub,
             sat_cpu_id() ? "slave" : "master", addr, why, sat_peek32(addr), sat_peek32(addr + 4u), sat_peek32(addr + 8u), sat_peek32(addr + 12u));
    if (g_nstub <= 8) {
        port_log("stub: r8..r14 %08x %08x %08x %08x %08x %08x %08x; words before r9: %08x %08x %08x %08x\n", sh4_r(8), sh4_r(9), sh4_r(10),
                 sh4_r(11), sh4_r(12), sh4_r(13), sh4_r(14), sat_peek32(sh4_r(9) - 16u), sat_peek32(sh4_r(9) - 12u), sat_peek32(sh4_r(9) - 8u),
                 sat_peek32(sh4_r(9) - 4u));
        sat_where();
    }
    stub_stop(addr, what);
}

static void stub_named(u32 addr) { stub_why(addr, "no translated function", "FATAL MISSING DISPATCH"); }

u32 sat_absent(u32 addr)
{
    if (sat_interp_declines(addr)) return 0; /* the interpreter branched here: it runs the code that is there itself */
    if (sat_fallback_on && sat_fallback_ok(addr)) { /* the interpreter runs the code that is there, in this frame (sat_interp.c) */
        TcArgs a;
        memset(&a, 0, sizeof a);
        for (int i = 0; i < 4; i++) a.r[i] = cur->r[4 + i], a.rlo[i] = cur->in_r[i];
        return sat_interp_marked((u32)(cur - g_cpu), cur->depth, addr, sat_entry_sp, &a, 0); /* the rest of this frame */
    }
    stub_why(addr, "no matching translation (the code there is not the code translated)", "FATAL STUB");
    return 0;
}

/* ---- the two CPUs */
static u32 g_switches; /* CPU switches and interrupts so far: --fallback check compares only calls with none inside */
static void switch_to(SatCpu *to)
{
    g_switches++;
    cur->entry_sp = sat_entry_sp;
    cur->ret_next = sat_ret;
    cur = to;
    sat_ret = to->ret_next ? to->ret_next : SAT_PR_NONE;
    sat_entry_sp = to->entry_sp;
    sat_mem_cpu((int)(to - g_cpu));
    SwitchToFiber(to->fiber);
}

/* the other CPU gets a turn, if it has a program running */
void sat_cpu_yield(void)
{
    if (!g_cpu[SLAVE].alive) return;
    switch_to(cur == &g_cpu[MASTER] ? &g_cpu[SLAVE] : &g_cpu[MASTER]);
    if (g_dead && cur == &g_cpu[MASTER]) {
        DeleteFiber(g_dead);
        g_dead = NULL;
    }
}

/* a read of the cache-through mirror or a CPU's own flag register: probably a wait on the other CPU */
void sat_poll_hint(u32 every)
{
    if (cur == &g_cpu[SLAVE] && g_slave_run) {
        if (every > 8u && g_slave_budget) { g_slave_budget--; return; } /* a ring read: not a wait */
        g_slave_run = 0;
        sat_cpu_yield();
        return;
    }
    if (++cur->hint >= every) {
        cur->hint = 0;
        if (cur == &g_cpu[MASTER]) {
            sat_tt.hint++;
            sat_perf_poll();
            sat_wait_poll(); /* the flag may be one the vertical-blank handler sets */
        }
        sat_cpu_yield();
    }
}

/* a long run of plain reads: a loop waiting for a flag, so an interrupt may be due and the other CPU may have to act */
void sat_busy_poll(void)
{
    if (cur == &g_cpu[SLAVE]) {
        if (g_slave_run && g_slave_budget) { /* a command handler that walks a long list: not a wait either */
            g_slave_budget = g_slave_budget > 65536u ? g_slave_budget - 65536u : 0;
            return;
        }
        g_slave_run = 0;
    }
    if (cur == &g_cpu[MASTER]) {
        sat_tt.busy++;
        sat_perf_poll();
        sat_wait_poll();
    }
    sat_cpu_yield();
}

static VOID CALLBACK slave_proc(PVOID unused)
{
    (void)unused;
    sat_stack_clean(1);
    for (;;) {
        u32 entry = sat_peek32(0x06000250u);
        SatCpu *s = &g_cpu[SLAVE];
        s->depth = 0;
        s->sp = 0;
        s->hint = g_slave_hint0; /* 0, or the count it had when a state was saved (sat_call_loaded) */
        g_slave_hint0 = 0;
        port_log("slave: starts at %08x\n", entry);
        if (!sat_slave_worker_resume()) sat_call(g_slave_sp, entry, 0, 0, 0, 0);
        port_log("slave: its program returned; waiting for MINIT\n");
        s->alive = 0;
        g_dead = s->fiber;
        s->fiber = NULL;
        switch_to(&g_cpu[MASTER]);
    }
}

/* MINIT: the master signals the slave's input capture. The slave's idle loop (BIOS) starts the program whose entry is
 * in work RAM 0x06000250; a running program sees the flag in its own timer registers. */
void sat_minit(void)
{
    SatCpu *s = &g_cpu[SLAVE];
    sat_mem_icf(SLAVE);
    if (!s->alive && sat_peek32(0x06000250u)) {
        static int once;
        /* a window makes the thread a fiber first (port/base/host_modal.cpp): ConvertThreadToFiber fails then, and the
         * NULL it returned was the slave's switch back (Dragon Force's windowed launch, 2026-11-16) */
        if (!g_cpu[MASTER].fiber) g_cpu[MASTER].fiber = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(NULL);
        if (g_dead) {
            DeleteFiber(g_dead);
            g_dead = NULL;
        }
        s->fiber = CreateFiberEx(0, 16u << 20, 0, slave_proc, NULL);
        s->alive = 1;
        (void)once;
    }
    if (s->alive && cur == &g_cpu[MASTER]) {
        g_slave_run = 1;
        g_slave_budget = SLAVE_BUDGET;
        sat_cpu_yield();
    }
}

/* SMPC SSHOFF: the slave stops where it is; SSHON then leaves it in the BIOS idle loop, waiting for MINIT to start the
 * program whose entry is in work RAM 0x06000250. The master calls this, so the slave's fiber is suspended. */
void sat_slave_off(void)
{
    SatCpu *s = &g_cpu[SLAVE];
    if (cur == s) return;
    sat_task_cpu_off(SLAVE);
    if (s->fiber) {
        DeleteFiber(s->fiber);
        s->fiber = NULL;
    }
    if (s->alive) port_log("slave: stopped (SSHOFF)\n");
    s->alive = 0;
    s->depth = 0;
    s->hint = 0;
}

void sat_sinit(void) { sat_mem_icf(MASTER); }

#if SAT_CALL_HOOKS
/* the kit's hooks that can run game code of their own: no safe point inside them (sat_state.c) */
static int hook_logos(const TcArgs *a, u32 *r) { int d; g_hook++, d = sat_logos_skip(a, r), g_hook--; return d; }
static int hook_movie(const TcArgs *a, u32 *r) { int d; g_hook++, d = sat_movie_play(a, r), g_hook--; return d; }
static int hook_menus(u32 fn, const TcArgs **a, TcArgs *tmp, u32 *r) { int d; g_hook++, d = sat_menus_enter(fn, a, tmp, r), g_hook--; return d; }
#endif

/* every 4096th call: pending interrupts and the other CPU's turn (translated code's time, sat.h) */
static void call_tick(u32 target, u32 ret)
{
    SatCpu *c = cur;
    if (sat_tt.calls_vb && sat_vblank_count() == sat_tt.calls_vb)
        port_log("tick %s %08x ret %08x depth %d reads %u steps %llu\n", c == &g_cpu[SLAVE] ? "S" : "M", target, ret, c->depth,
                 sat_mem_reads(), (unsigned long long)sat_steps);
    if ((++c->calls & 0xfffu) == 0) {
        if (c == &g_cpu[SLAVE] && g_slave_run && g_slave_budget) g_slave_budget = g_slave_budget > 4096u ? g_slave_budget - 4096u : 0;
        else {
            if (c == &g_cpu[MASTER]) sat_tt.callpoll++, sat_irq_poll();
            sat_cpu_yield();
        }
    }
}
