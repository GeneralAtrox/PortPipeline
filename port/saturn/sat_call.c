/* Calls between translated functions, the register state they share, and the two SH-2s.
 * The translator's C takes a callee's arguments as a TcArgs block (r4..r7, the 8 words at the call's sp, r0..r3) and
 * keeps r8..r14 in a shared array between functions (sh4_r / sh4_set_r). tc_call finds the callee by guest address
 * in the generated table, gives it a fresh frame on the guest stack below every live frame (each function's push
 * bound is known from its text, and a computed stack move reports its real sp as it moves: tools/gen_saturn.py)
 * and runs it. An address with no translated function is a
 * logging stub that returns 0, named once, so a boot run lists what is missing; with --fallback on the SH-2 interpreter
 * runs it instead and counts it (sat_interp.c); --fallback check also runs translated functions there and compares.
 * The master SH-2 runs on the game's thread; the slave runs on a Windows fiber of its own, started when the master
 * signals it (MINIT) the way the BIOS' idle loop jumps to the entry in work RAM 0x06000250. The two take turns at the
 * points where a real CPU would wait for the other: a tc_spin, a poll of the cache-through mirror (the shared
 * mailboxes), the slave's poll of its own timer flags, and every 4096 calls. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "sat.h"
#include "sat_cpu.h"
#include "sat_sys.h"
#include "work_count.h"
#include "save_state.h"
#include "../../targets/saturn_sh2/port/sat_direct_call.h"

SatCpu g_cpu[2] = {{.sr = 0xf0u}, {.sr = 0xf0u}};
static SatCpu *cur = &g_cpu[MASTER];
/* The slave runs from a MINIT until it waits for the next one (or a budget of polls and calls runs out): the real slave
 * is concurrent and fast, so it is idle again before the master's next write; sliced by the master's polls it would
 * stop inside a record of the command ring (a cache-through read counts as a poll) and read the master's next frame. */
static int g_slave_run;
static u32 g_slave_budget;
enum { SLAVE_BUDGET = 60000000 };
u32 sat_entry_sp;
static const int kMaxStubs = 4096;
static u32 *g_stub_seen;
static int g_nstub;
static void *g_dead;
static u32 g_slave_sp = 0x060fbc00u;
static u32 g_watch_saved;
void sat_set_watch_saved(u32 on) { g_watch_saved = on; }
/* A call from a function on the guest stack gives its r15 (tc_call_sp): the callee's frame starts there, as on the CPU, so
 * it finds every stack word the caller pushed, past a TcArgs' 8 too (Robo Pit's 06034204 passes 06054440 nine). */
static u32 g_call_sp;
static int g_irq, g_hook; /* an interrupt handler, a kit hook (logos, movie, menus, feature hooks) running: no safe point */
static u32 g_slave_hint0; /* the slave's poll count when a load starts it again */
int sat_body_nest;
u32 tc_call_sp(u32 target, const TcArgs *a, u32 sp) { g_call_sp = sp; return tc_call(target, a); }
/* A function whose r15 moves by a computed amount gives its real sp after each move (tools/gen_saturn.py track_sp): it is
 * the lowest word in use, so a callee placed without an sp, and an interrupt taken inside the function (sat_call_here),
 * go below it, as on the CPU, not below a bound guessed for it. */
void sat_sp_at(u32 sp) { cur->sp = sp; }
static u32 g_trace, g_trace_ret, g_trace_from, g_trace_count, g_trace_vb;
void sat_set_trace(u32 n) { g_trace = n; g_trace_ret = n != 0; }
/* --trace: a call the interpreter makes in place (sat_interp.c), logged as call_in logs one, with the time counts */
void sat_trace_icall(u32 tgt, u32 sp)
{
    if (g_trace && g_trace--)
        port_log("icall %s %08x sp %08x s %08x %08x %08x reads %u steps %llu\n", cur == &g_cpu[SLAVE] ? "S" : "M", tgt, sp, sat_peek32(sp),
                 sat_peek32(sp + 4u), sat_peek32(sp + 8u), sat_mem_reads(), (unsigned long long)sat_steps);
}
void sat_set_trace_vb(u32 vb, u32 n) { g_trace_vb = vb ? vb : 0; g_trace_count = n; }
void sat_set_trace_from(u32 addr, u32 n) { g_trace_from = addr, g_trace_count = n; }

u32 sat_ret = SAT_PR_NONE;
static int g_pr_once, g_pr_once_d;
static u32 g_pr_once_v;
void sat_pr_once(int on, u32 pr) { g_pr_once = on, g_pr_once_d = cur->depth, g_pr_once_v = pr; }
u32 sat_pr_in(void)
{
    if (g_pr_once && cur->depth == g_pr_once_d) return g_pr_once = 0, g_pr_once_v;
    return cur->depth >= 0 && cur->depth <= MAXDEPTH + 1 ? cur->site[cur->depth] : SAT_PR_NONE;
}
/* a frame opened: the PR its caller handed it and the caller's r8..r14 (sat.h sat_at) */
static void frame_site(SatCpu *c, u32 site)
{
    if (c->depth < 0 || c->depth > MAXDEPTH + 1) return;
    c->site[c->depth] = site;
    memcpy(c->saved[c->depth], &c->r[8], sizeof c->saved[0]);
}

u32 sh4_r(int index) { return cur->r[index & 15]; }
u32 sat_in_r(int i) { return cur->in_r[i & 3]; }
/* T across a jump. The translator splits a function at a block a jump reaches, and the block can start with a bt/bf on
 * the T the jumper set (Dragon Force's load menu, 060143f8 to 06014464: its row loop never ended, its sprites ran over
 * /0's code at 060e9cc8 and the menu hung). The jumper hands T over (sat_set_t); only the jump's target gets it. */
static u32 g_t_next[2], g_t_has[2], g_t_in[2];
#define T_CPU (cur == &g_cpu[SLAVE])
void sat_set_t(u32 t) { g_t_next[T_CPU] = t & 1u, g_t_has[T_CPU] = 1; }
u32 sat_in_t(void) { return g_t_in[T_CPU]; }
void sh4_set_r(int index, u32 value) { cur->r[index & 15] = value; }
u32 sh4_stc_sr(void) { return cur->sr; }
void sh4_ldc_sr(u32 value)
{
    SatCpu *c = cur;
    if (((value ^ c->sr) & 0xf0u) && c->depth > 0 && c->depth <= 512) {
        c->srlvl[c->nsr & 7u] = (value >> 4) & 15u;
        c->srlog[c->nsr++ & 7u] = c->stack[c->depth - 1];
    }
    c->sr = value & 0x3f3u;
}
u32 sh4_stc_gbr(void) { return cur->gbr; }
void sh4_ldc_gbr(u32 value) { cur->gbr = value; }
u32 sat_sr(void) { return cur->sr; }
int sat_cpu_id(void) { return (int)(cur - g_cpu); }

void sat_call_init(void) { g_stub_seen = (u32 *)calloc((size_t)kMaxStubs, sizeof(u32)); }
void sat_set_slave_sp(u32 sp) { g_slave_sp = sp; }

#include "sat_slave_state.h"
#include "sat_call_cpu.h"

/* Runs a function at the entry sp `top`. A function that ends in a jump to another (an SH-2 `jmp`, here a tail call made
 * with tc_tail) leaves the jump pending and returns; the next runs in the same frame, so a chain of them (SGL's polygon
 * transform steps through a table of code addresses) does not grow the C stack. */
static u32 run_frame(const SatFn *f, u32 top, const TcArgs *a, int stack_args)
{
    SatCpu *c = cur;
    u32 r;
    for (;;) {
        c->r[4] = a->r[0], c->r[5] = a->r[1], c->r[6] = a->r[2], c->r[7] = a->r[3];
        c->r[1] = a->rlo[1], c->r[2] = a->rlo[2], c->r[3] = a->rlo[3]; /* r1..r3 for exit_regs: a callee that does not write one hands the caller's back */
        if (stack_args)
            for (int i = 0; i < 8; i++) wr32(top + 4u * (u32)i, a->s[i]);
        { int k = c == &g_cpu[SLAVE]; g_t_in[k] = stack_args == 2 && g_t_has[k] ? g_t_next[k] : 0; g_t_has[k] = 0; } /* a jump's T only */
        stack_args = 1;
        sat_entry_sp = top;
        c->sp = top - f->frame;
        for (int i = 0; i < 4; i++) c->in_r[i] = a->rlo[i];
        r = sat_task_flags && sat_task_flags[f - sat_fns] ? sat_task_run(f, top, a) : f->fn(a->r[0], a->r[1], a->r[2], a->r[3]); /* sat_task.c */
        c = cur;
        if (!c->tail) return r;
        c->tail = 0;
        stack_args = 2; /* (a jump: its T, sat_set_t; the stack words are written all the same) */
        a = &c->tail_args;
        f = find(c->tail_target);
        if (c->tail_sp) top = c->tail_sp; /* the CPU keeps r15 across a jump: the target's pops and pushes meet the frame it was jumped from */
        if (c->depth >= 0 && c->depth <= MAXDEPTH + 1) c->ftop[c->depth] = top | (c->ftop[c->depth] & 1u);
        if (g_trace && g_trace--) port_log("tail %s %08x (%08x %08x %08x %08x) sp %08x\n", c == &g_cpu[SLAVE] ? "S" : "M", f->addr, a->r[0], a->r[1], a->r[2], a->r[3], top);
        c->last[c->nlast++ & 63u] = f->addr;
        if (c->depth <= 512) c->stack[c->depth - 1] = f->addr;
    }
}

/* --fallback on: the SH-2 interpreter runs code that has no translated function, counted (sat_interp.c), on a frame of its
 * own as a translated callee would have */
static u32 fallback_run(u32 addr, u32 top, const TcArgs *a, int stack_args, u32 site, int sp_given)
{
    SatCpu *c = cur;
    u32 saved_sp = c->sp, saved_entry = sat_entry_sp, r;
    if (c->depth < 512) c->stack[c->depth] = addr & 0xdfffffffu;
    c->last[c->nlast++ & 63u] = addr;
    if (++c->depth > MAXDEPTH) {
        sat_where();
        port_exit("call depth over 400", 1);
    }
    c->popped[c->depth] = 0;
    frame_site(c, site);
    c->ftop[c->depth] = top | (sp_given ? 0u : 1u); /* top is the caller's r15 when the call gave it */
    sat_entry_sp = top;
    r = sat_interp_marked((u32)(c - g_cpu), c->depth, addr, top, a, stack_args); /* the sampler sees it interpreted */
    c = cur;
    c->depth--;
    c->sp = saved_sp;
    sat_entry_sp = saved_entry;
    return r;
}

#include "../../targets/saturn_sh2/port/sat_call_check.inc"

u32 sat_call(u32 sp, u32 addr, u32 a0, u32 a1, u32 a2, u32 a3)
{
    const SatFn *f = find(addr);
    SatCpu *c = cur;
    u32 saved_sp = c->sp, saved_entry = sat_entry_sp, r;
    TcArgs a = {{a0, a1, a2, a3}};
    if (!f) {
        if (sat_fallback_on && sat_fallback_ok(addr)) return fallback_run(addr, sp, &a, 0, SAT_PR_NONE, 0);
        stub_named(addr);
        return 0;
    }
    if (c->depth < 512) c->stack[c->depth] = addr;
    c->last[c->nlast++ & 63u] = addr;
    if (++c->depth > MAXDEPTH) {
        sat_where();
        port_exit("call depth over 400", 1);
    }
    c->popped[c->depth] = 0;
    frame_site(c, SAT_PR_NONE);
    c->ftop[c->depth] = sp | 1u;
    r = run_frame(f, sp, &a, 0);
    c = cur;
    c->depth--;
    c->sp = saved_sp;
    sat_entry_sp = saved_entry;
    return r;
}

/* the kit's hooks that can run game code of their own: no safe point inside them (sat_state.c) */
static int hook_logos(const TcArgs *a, u32 *r) { int d; g_hook++, d = sat_logos_skip(a, r), g_hook--; return d; }
static int hook_movie(const TcArgs *a, u32 *r) { int d; g_hook++, d = sat_movie_play(a, r), g_hook--; return d; }
static int hook_menus(u32 fn, const TcArgs **a, TcArgs *tmp, u32 *r) { int d; g_hook++, d = sat_menus_enter(fn, a, tmp, r), g_hook--; return d; }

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

static __inline const SatFn *call_target(u32 target, const SatFn *bound)
{
    if (!bound || g_nir || (bound->ovl && g_noir)) return find(target);
    if (sat_fallback_on == 2) check_binding(target, bound);
    return bound;
}

/* quiet: a call the live build's interpreter made in place (sat_ovl_call): no save point, work count, call count, hooks */
static u32 call_in(u32 target, const TcArgs *a, int quiet, const SatFn *bound)
{
    u32 site = sat_ret; sat_ret = SAT_PR_NONE; /* the PR this call hands the callee (sat.h sat_at), taken before anything runs */
    u32 csp = g_call_sp; g_call_sp = 0; /* the caller's r15 at the call, from tc_call_sp */
    if (!quiet && save_state_pending && cur == &g_cpu[MASTER]) sat_state_point(target, a, site, csp); /* a save or load waits (sat_state.c) */
    if (!quiet) work_add(WC_GUEST_CALLS, 1);
    if (sat_prof_calls_on) sat_prof_call(target); /* --prof-calls: by caller and target (sat_prof.c) */
    const SatFn *f;
    SatCpu *c = cur;
    u32 top, saved_sp = c->sp, saved_entry = sat_entry_sp, r;
    if (!quiet) call_tick(target, site);
    c = cur;
    f = call_target(target & 0xdfffffffu, bound);
    if (sat_task_on && sat_task_call(target & 0xdfffffffu, a, &r)) return r; /* a setjmp or longjmp between guest tasks (sat_task.c) */
    if (!f) {
        SatNative nat;
        for (int i = 0; i < 4; i++) c->r[4 + i] = a->r[i]; /* a callee that does not touch r4..r7 leaves its arguments in them */
        nat = sat_bios_native(target & 0xdfffffffu);
        if (nat) return nat(a->r[0], a->r[1], a->r[2], a->r[3]);
        if (sat_fallback_on && sat_fallback_ok(target)) return fallback_run(target, csp ? csp : (c->sp ? c->sp : 0x060ffc00u) - 32u, a, 1, site, csp != 0);
        stub_named(target);
        return 0;
    }
    if (!quiet && f->addr == sat_logo_fn && hook_logos(a, &r)) return r; /* an opening logo skipped (sat_logos.c) */
    if (!quiet && f->addr == sat_movie_fn && hook_movie(a, &r)) return r; /* game.json movie: the host plays it (sat_movie.c) */
    TcArgs menu; if (!quiet && sat_menus_on && hook_menus(f->addr, &a, &menu, &r)) return r; /* the kit's in-game menus (sat_menus.c) */
    top = csp ? csp : (c->sp ? c->sp : 0x060ffc00u) - 32u;
    if (g_trace_vb && sat_vblank_count() >= g_trace_vb) {
        g_trace_vb = 0;
        sat_set_trace(g_trace_count);
    }
    if (g_trace_from && f->addr == g_trace_from) {
        g_trace_from = 0;
        sat_set_trace(g_trace_count);
    }
    if (g_trace && g_trace--) port_log("call %s %08x (%08x %08x %08x %08x) sp %08x r8 %08x s %08x %08x %08x reads %u steps %llu\n", c == &g_cpu[SLAVE] ? "S" : "M", f->addr, a->r[0], a->r[1], a->r[2], a->r[3], top, sh4_r(8),
                                       a->s[0], a->s[1], a->s[2],
                                       sat_mem_reads(), (unsigned long long)sat_steps);
    c->last[c->nlast++ & 63u] = target;
    if (c->depth < 512) c->stack[c->depth] = f->addr;
    if (++c->depth > MAXDEPTH) {
        sat_where();
        port_exit("call depth over 400", 1);
    }
    c->popped[c->depth] = 0;
    frame_site(c, site);
    c->ftop[c->depth] = top | (csp ? 0u : 1u);
    u32 keep[7]; for (int k = 0; k < 7; k++) keep[k] = sh4_r(8 + k);
    SatFeat feat; if (!quiet) g_hook++, a = sat_feat_enter(f->addr, a, &feat), g_hook--; /* the feature hooks on this call, before and after (sat_call_feat.c) */
    r = !quiet && sat_fallback_on == 2 && !check_busy() && !(sat_task_flags && sat_task_flags[f - sat_fns]) && sat_fallback_ok(f->addr) && check_want(f->addr)
            ? check_call(f, top, a)
            : run_frame(f, top, a, 1);
    if (!quiet) g_hook++, r = sat_feat_leave(f->addr, a, r), g_hook--;
    if (g_watch_saved) sat_saved_note(f->addr, keep);
    cur->last_top = top;
    if (g_trace_ret && g_trace) port_log("ret %08x = %08x\n", f->addr, r);
    c = cur;
    c->depth--;
    c->sp = saved_sp;
    sat_entry_sp = saved_entry;
    return r;
}

u32 tc_call(u32 target, const TcArgs *a) { return call_in(target, a, 0, NULL); }

u32 sat_direct_call_sp(u32 target, const TcArgs *a, u32 sp, const SatFn *bound)
{
    g_call_sp = sp;
    return call_in(target, a, 0, bound);
}

/* sat.h sat_ovl_call: what the interpreter's translated() said in the live build, where overlay rows were not there */
static int live_translated(u32 t, const SatFn *bound)
{
    const SatFn *f = call_target(t, bound);
    if (f && !f->ovl) return sat_fn_resident(f);
    return sat_bios_native(t) != 0;
}

/* the 8 stack words read as the interpreter's call out reads them (counted bus reads) */
static void stack_reads(TcArgs *b, const TcArgs *a, u32 sp)
{
    *b = *a;
    for (int i = 0; i < 8; i++) b->s[i] = rd32(sp + 4u * (u32)i);
}

static u32 ovl_call_in(u32 target, const TcArgs *a, u32 sp, const SatFn *bound)
{
    TcArgs b;
    if (sat_time_calls || live_translated(target & 0xdfffffffu, bound)) {
        stack_reads(&b, a, sp ? sp : sat_entry_sp); /* sp 0: a caller that never moved r15 (the kit places the frame) */
        g_call_sp = sp;
        return call_in(target, &b, 0, bound);
    }
    g_call_sp = sp;
    return call_in(target, a, 1, bound);
}

u32 sat_ovl_call(u32 target, const TcArgs *a, u32 sp) { return ovl_call_in(target, a, sp, NULL); }
u32 sat_direct_ovl_call(u32 target, const TcArgs *a, u32 sp, const SatFn *bound)
{
    return ovl_call_in(target, a, sp, bound);
}

u32 sat_ovl_tail(u32 target, const TcArgs *a, u32 sp)
{
    TcArgs b;
    u32 t = target & 0xdfffffffu;
    if (!sat_time_calls && !live_translated(t, NULL)) return tc_tail_sp(target, a, sp); /* in place, quiet */
    stack_reads(&b, a, sp);
    if (sat_time_calls) return tc_tail_sp(target, &b, sp);
    if (!find(t)) return tc_call_sp(target, &b, sp); /* a BIOS service: the interpreter's call out */
    call_tick(target, sat_ret); /* the interpreter's jump out is a call: counted, then the target runs in this frame */
    return tc_tail_sp(target, &b, sp);
}

/* A call that comes back to a label of the function that made it (see sat_pr_popped) is one routine split in two: the
 * callee works on the stack words the caller passed it (a loop counter, say) and the caller carries on with them. */
void sat_window_back(u32 sp)
{
    for (int i = 0; i < 8; i++) wr32(sp + 4u * (u32)i, rd32(cur->last_top + 4u * (u32)i));
}

/* A function that restores pr from its stack returns past the call site that set pr to one of its own labels (the way SGL
 * jumps into the middle of a handler); sat_pr_popped marks the running frame, and the call site asks sat_pr_took. */
void sat_pr_popped(void) { if (cur->depth <= MAXDEPTH) cur->popped[cur->depth] = 1; }
/* A routine that ends add #n,r15 / rts takes its caller's pushed arguments off the stack (Dragon Force's FIELD0 06050b0c).
 * A translated caller adds n back itself (gen_saturn's callee_pops); an interpreted one asks here, through call_out. */
void sat_sp_popped(u32 n) { if (cur->depth <= MAXDEPTH) cur->sp_pop[cur->depth] = n; }
int sat_pr_took(void)
{
    int d = cur->depth + 1, v;
    if (d > MAXDEPTH) return 0;
    v = cur->popped[d];
    cur->popped[d] = 0;
    return v;
}

/* A jump to another function as the last thing a function does: the target runs in this function's frame once it returns */
u32 tc_tail(u32 target, const TcArgs *a)
{
    SatCpu *c = cur;
    u32 t = target & 0xdfffffffu;
    if (!find(t)) return tc_call(target, a); /* a BIOS routine or a stub: nothing to run in this frame */
    c->tail = 1;
    c->tail_target = t;
    c->tail_args = *a;
    c->tail_sp = 0;
    return 0;
}

/* A jump made with the function's frame still open (a loop's tail, an interpreter's handler: SGL's transform routines push
 * their registers in one function and pop them in another): the target starts at the jumper's r15, not at the entry sp, so
 * what it pops is what the jumper pushed. The stack words are already in place, so the arguments' window is not copied. */
u32 tc_tail_sp(u32 target, const TcArgs *a, u32 sp)
{
    u32 t = target & 0xdfffffffu, r;
    /* a guest task's setjmp or longjmp is the kit's to run first, as tc_call does (sat_task.c): KRNL's longjmp has no
     * translated function, and interpreted it restores r15 and pr but switches no fiber, so the resumed task never runs
     * (Saturn Bomberman's 060061e6, jumped to from 06006174's open frame: every run stopped at vertical blank 6, 2026-11-17) */
    if (sat_task_on && sat_task_call(t, a, &r)) return r;
    if (!find(t) && sat_fallback_on && sat_fallback_ok(t) && !sat_bios_native(t)) { /* the interpreter starts at the jumper's r15 */
        sat_interp_tail_next();
        return fallback_run(t, sp, a, 0, sat_pr_in(), 1); /* a jump: the frame's own PR, at the jumper's real r15 */
    }
    r = tc_tail(target, a);
    if (cur->tail) cur->tail_sp = sp;
    return r;
}

#include "sat_call_state.h"
