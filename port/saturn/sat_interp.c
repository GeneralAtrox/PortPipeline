/* The SH-2 interpreter fallback: an onboarding and bring-up aid, not a play path.
 * A call or jump from translated code to an address with no translated function was a STUB that returned 0 and the game
 * stalled (Saturn Bomberman: five of its eight onboarding rounds were such a stop, 2026-11-16). With --fallback on (the
 * onboard tool's boot runs) the kit runs that code here instead, on the same CPU state as translated code (sat_call.c's
 * SatCpu: r1..r14 shared, SR and GBR, r15 the guest stack, memory through the kit's bus rd/wr), and carries on. A call
 * the interpreted code makes to an address that has a translated function (or a BIOS service) goes back to translated C
 * through tc_call_sp, so a translated function always wins and control returns to translated code as soon as it can.
 * Each address that ran here is counted (entries, instructions) with the translated call chain at its first entry and
 * logged as "FALLBACK" lines plus a "fallbacks:" summary at exit; tools/AutoOnboard/onboard_sat.py reads them, reports the count and
 * feeds the addresses to the next translation as seeds, so the count is driven towards zero (tmcleroy/satrecomp's
 * "fallback, counted, drive to zero" is the model; the idea only, no code: that project is GPL-3).
 * Nearest existing: the judge's oracle TcEmu (targets/saturn_sh2, Java over Ghidra p-code) - it cannot run inside the
 * 32-bit kit and shares no state with it. The SH-2 decode here is written from the SH7604 instruction set; the
 * division step follows the manual's DIV1 description.
 * --fallback check (a test of this interpreter, not a mode to play in): every translated function's first three calls
 * also run here, from the same state, in a pure mode that touches work RAM only, and r0, r8..r14 and work RAM are compared
 * with what the translated C did (sat_call.c check_call); the translated result is what the game keeps.
 * Off (the default for play runs) nothing here runs and a missing function is a STUB, as before. Timing: about 480,000
 * instructions are one frame of a 28.6 MHz SH-2, so every 2^19 instructions the master waits for the next vertical blank
 * (tc_spin), and the bus's own read count still gives interrupts and the other CPU their turns. The count is sat_steps
 * (sat.h, the time model): translated overlay code counts into it the same way (tc_steps, sat_steps_slow below). */
#include <stdlib.h>
#include <string.h>
#include "sat.h"
#include "sat_cpu.h"
#include "sat_sys.h"

typedef long long fb_s64;
typedef unsigned long long fb_u64;

int sat_fallback_on;
void sat_fallback_option(const char *v) { sat_fallback_on = !v ? 0 : !strcmp(v, "on") ? 1 : !strcmp(v, "check") ? 2 : 0; }

SatCpu *sat_cpu_cur(void);           /* sat_call.c */
const SatFn *sat_find_fn(u32 addr);  /* sat_call.c */

enum { FB_MAX = 4096, SPIN_STEPS = SAT_STEP_Q };
#define SENT 0xfffffff0u
typedef struct {
    u32 addr, entries, nested, chain[4];
    fb_u64 steps;
} FbRow;
static FbRow *g_fb;
static int g_nfb, g_faults;
static fb_u64 g_interpreted; /* sat_steps also counts translated bodies and timing advances */
fb_u64 sat_steps; /* the SH-2 instructions run, interpreted or by tc_steps (sat.h); both CPUs; saved in states */
int sat_time_calls; /* --time-model calls: translated code's time by its calls only (tc_steps does nothing) */
void sat_time_model_option(const char *v) { sat_time_calls = v && !strcmp(v, "calls"); }
static u32 g_vbr = 0x06000000u;
static u32 g_past;       /* interpreted code that returned past its caller (its pr came off the stack) */
static int g_entry_tail; /* the next sat_interp is a jump from an open frame (tc_tail_sp): its return is the jumper's */
void sat_interp_tail_next(void) { g_entry_tail = 1; }

#include "sat_interp_mem.h"

/* code runs from work RAM only: the kit has no BIOS image to interpret */
int sat_fallback_ok(u32 a)
{
    a &= 0xdfffffffu;
    return !(a & 1u) && ((a >= 0x06000000u && a < 0x06100000u) || (a >= 0x00200000u && a < 0x00300000u));
}

static FbRow *fb_note(u32 addr, int nested)
{
    SatCpu *c = sat_cpu_cur();
    if (g_pure) return NULL;
    addr &= 0xdfffffffu;
    for (int i = 0; i < g_nfb; i++)
        if (g_fb[i].addr == addr) {
            g_fb[i].entries++;
            return &g_fb[i];
        }
    if (!g_fb) g_fb = (FbRow *)calloc(FB_MAX, sizeof *g_fb);
    if (!g_fb || g_nfb >= FB_MAX) return NULL;
    FbRow *r = &g_fb[g_nfb++];
    r->addr = addr, r->entries = 1, r->nested = (u32)nested;
    int top = c->depth > 0 && c->depth <= 512 && c->stack[c->depth - 1] == addr; /* its own frame, pushed by fallback_run */
    for (int k = 0; k < 4; k++) {
        int d = c->depth - 1 - top - k;
        r->chain[k] = d >= 0 && d < 512 ? c->stack[d] : 0;
    }
    port_log("FALLBACK #%d (%s): %08x has no translated function; the SH-2 interpreter runs it%s; from %08x < %08x < %08x < %08x\n",
             g_nfb, sat_cpu_id() ? "slave" : "master", addr, nested ? " (called by interpreted code)" : "", r->chain[0], r->chain[1],
             r->chain[2], r->chain[3]);
    return r;
}

static void fault(u32 pc, u32 op, const char *why)
{
    if (g_pure) {
        g_pure_bad = 1;
        return;
    }
    if (++g_faults <= 32) port_log("FALLBACK FAULT: %s at %08x (op %04x); the interpreted call returns r0\n", why, pc, op);
}

#include "sat_interp_step.h"
#include "sat_block_run.h"

/* A branch or call from interpreted code to an address whose translation is of other code (an overlay's: gen_saturn.py
 * --guard, the translation's first 16 bytes are not in memory) is declined: the translated function's guard reaches
 * sat_absent at once, which hands it back here (sat_interp_declines) instead of starting a nested interpreter, and the
 * code that is there runs on in this run. Before, each such branch was a call out that never returned to its loop:
 * Dragon Force's battle (DF.BIN over /0 at 06010000) loops back with bf/s to 06010cb0, the start of a /0 function, so
 * every turn of the loop nested one more frame until "call depth over 400" at vertical blank 12,120 (2026-11-17).
 * Addresses declined are remembered with the 16 bytes that were there, so a loop pays for the call out once. */
static u32 g_decline_at[2];
static int g_decline_depth[2], g_declined[2]; /* per SH-2: the other CPU's turn can come inside a call out */
enum { NORES = 64 };
static struct { u32 addr, w[4]; } g_nores[NORES];
static u32 g_ndeclined;
int sat_interp_declines(u32 addr)
{
    int id = sat_cpu_id() & 1;
    if (!g_decline_at[id] || (addr & 0xdfffffffu) != g_decline_at[id] || sat_cpu_cur()->depth != g_decline_depth[id]) return 0;
    g_decline_at[id] = 0, g_declined[id] = 1;
    return 1;
}
void sat_interp_resident_seen(void) { g_decline_at[sat_cpu_id() & 1] = 0; } /* the translation's guard held: its body runs */
static int nores_hit(u32 t)
{
    int i = (int)((t >> 1) & (NORES - 1));
    return g_nores[i].addr == t && code32(t) == g_nores[i].w[0] && code32(t + 4u) == g_nores[i].w[1] && code32(t + 8u) == g_nores[i].w[2] &&
           code32(t + 12u) == g_nores[i].w[3];
}
static void nores_note(u32 t)
{
    int i = (int)((t >> 1) & (NORES - 1));
    g_nores[i].addr = t;
    for (int k = 0; k < 4; k++) g_nores[i].w[k] = code32(t + 4u * (u32)k); /* RAM, not the bus (see code_at) */
}

/* a call from interpreted code to translated C (or a BIOS service): r4..r7, the stack words and r0..r3 as TcArgs.
 * Returns 0 when the translation there was declined (not the code in memory): nothing ran, the interpreter runs it */
static int call_out(Ctx *x, u32 target)
{
    SatCpu *c = sat_cpu_cur();
    TcArgs a;
    u32 t = target & 0xdfffffffu;
    if (nores_hit(t)) return 0;
    memset(&a, 0, sizeof a);
    for (int i = 0; i < 4; i++) a.r[i] = x->R[4 + i], a.rlo[i] = x->R[i];
    for (int i = 0; i < 8; i++) a.s[i] = rd32(x->R[15] + 4u * (u32)i);
    for (int i = 1; i < 15; i++) c->r[i] = x->R[i];
    c->sp = x->R[15];
    int id = sat_cpu_id() & 1;
    g_decline_at[id] = t, g_decline_depth[id] = c->depth + 1, g_declined[id] = 0;
    sat_ret = x->pr == SENT ? SAT_PR_NONE : x->pr; /* the PR the SH-2 hands the callee (a call: the address after it) */
    int d = c->depth + 1;
    if (d <= MAXDEPTH) c->sp_pop[d] = 0;
    u32 r = tc_call_sp(target, &a, x->R[15]);
    int declined = g_declined[id];
    g_decline_at[id] = 0, g_declined[id] = 0;
    if (declined) {
        nores_note(t);
        if (++g_ndeclined <= 8) port_log("FALLBACK DECLINE: %08x's translation is not the code in memory; the interpreter runs it\n", t);
        return 0;
    }
    c = sat_cpu_cur();
    for (int i = 1; i < 15; i++) x->R[i] = c->r[i];
    x->R[0] = r;
    if (d <= MAXDEPTH) x->R[15] += c->sp_pop[d], c->sp_pop[d] = 0; /* a translated callee that took the caller's stack arguments */
    return 1;
}

static int translated(u32 t)
{
    if (g_pure) { /* pure: translated code is interpreted too; a BIOS service is outside the test */
        if (sat_bios_native(t & 0xdfffffffu)) g_pure_bad = 1;
        return 0;
    }
    const SatFn *f = sat_find_fn(t & 0xdfffffffu);
    /* an overlay row is code the live build interpreted: in the interp time model interpreted code runs it in place, as
     * there (its translation counts the same steps when translated code calls it) */
    if (f && !(f->ovl && !sat_time_calls)) return sat_fn_resident(f); /* an overlay's translation whose code is not in memory now: the interpreter runs what is */
    return sat_bios_native(t & 0xdfffffffu) != 0;
}

#include "sat_interp_slave.h"

static u32 run_context(u32 entry, Ctx x, u32 caller)
{
    SatCpu *c = sat_cpu_cur();
    FbRow *row = NULL;
    int entering = 1, was_block = 0;
    fb_u64 n0 = sat_steps, i0 = g_interpreted;
    int depth = 0, traps = 0, tail = g_entry_tail; /* depth: calls made inside the interpreted code that are still open */
    u32 *ftop = !g_pure && c->depth >= 0 && c->depth <= MAXDEPTH + 1 ? &c->ftop[c->depth] : NULL, had = ftop ? *ftop & 2u : 0u;
    int pid = sat_cpu_id() & 1, pbase = sat_ist_base[pid], pn = sat_ist_n[pid], pon = !g_pure; /* sat.h sat_ist: kept always (an interpreted
                                                 * main loop entered before the sampler starts never comes back) */
    if (pon) sat_ist_base[pid] = pn;
    g_entry_tail = 0;
    if (ftop) *ftop |= 2u; /* this frame runs interpreted: a save state resumes it so (sat_interp_resume) */
    u32 pc = entry & 0xdfffffffu;
    int root = pid == SLAVE && !g_pure && c->depth == 1;
    if (root) slave_enter(&x, &pc, entry);
    for (;;) {
        if (!sat_fallback_ok(pc)) {
            fault(pc, 0, "code outside work RAM");
            break;
        }
        sat_cpu_cur()->sp = x.R[15]; /* an interrupt's frame goes below the interpreted code's stack */
        u32 op = fetch(pc);
        SatBlockFn block = block_at(pc, op);
        int k;
        if (block) {
            k = block(&x, sat_cpu_cur(), &pc);
        } else {
            if (entering == 1) row = fb_note(pc, 0);
            else if (entering || was_block) fb_note(pc, 1);
            k = step(&x, op, pc);
        }
        entering = 0;
        was_block = block != NULL;
        if (g_pure) {
            if (g_pure_bad || k == K_SLEEP || ++sat_steps - n0 > 4000000u) {
                g_pure_bad = 1;
                break;
            }
        } else if (k == K_REDISPATCH) {
            pc = x.next;
            continue;
        } else sat_block_tick();
        if (k == K_TRAP) {
            int action = trap(&x, pc, op);
            if (action == 2) traps++;
            k = action ? K_NONE : K_FAULT;
        }
        if (k == K_NONE) {
            pc = x.next;
            continue;
        }
        if (k == K_FAULT) {
            fault(pc, op, (op >> 8) == 0xc3 ? "trapa" : "an instruction the SH-2 lacks");
            break;
        }
        if (k == K_SLEEP) {
            tc_spin();
            pc += 2u;
            continue;
        }
        if (k == K_RTE && depth == 0 && traps == 0) { /* an interrupt handler's return: sat_call_here pushed no frame and restores sr */
            run_slot(&x, fetch(pc + 2u), pc + 2u);
            break;
        }
        if (k == K_RTE) { /* pc and sr from the stack, the delay slot, then the return */
            u32 npc = rd32(x.R[15]), nsr = rd32(x.R[15] + 4u);
            if (traps) traps--;
            x.R[15] += 8u;
            run_slot(&x, fetch(pc + 2u), pc + 2u);
            set_sr(nsr);
            pc = npc;
            continue;
        }
        u32 tgt = x.tgt, slot = fetch(pc + 2u);
        if (run_slot(&x, slot, pc + 2u) != K_NONE) {
            fault(pc + 2u, slot, "a branch in a delay slot");
            break;
        }
        sat_steps++;
        if (k == K_RET) {
            if (tgt == caller) break;
            if (depth > 0) {
                depth--;
                if (pon && sat_ist_n[pid] > sat_ist_base[pid]) sat_ist_n[pid]--;
                pc = tgt;
                continue;
            }
            /* a return with no call of ours open, to a pr that came off the stack: the code returns for the frame below
             * (a jump from an open frame returns for its jumper; a called routine that pops its caller's pr returns past
             * it, which translated code marks with sat_pr_popped). Translated C carries on from here. */
            if (g_pure) {
                g_pure_bad = 1;
                break;
            }
            if (++g_past <= 16)
                port_log("FALLBACK RETURN: code entered at %08x returned to %08x, a pr off the stack (%s)\n", entry, tgt,
                         tail ? "for the open frame that jumped to it" : "past its caller: the call site sees a popped frame");
            if (!tail) sat_pr_popped();
            break;
        }
        if (translated(tgt) && call_out(&x, tgt)) { /* translated C wins: a call comes back here, a jump returns to our pr */
            if (k == K_CALL) {
                pc += 4u;
                continue;
            }
            if (x.pr == caller) break;
            pc = x.pr;
            continue;
        }
        if (!sat_fallback_ok(tgt)) {
            if (!g_pure && g_faults < 8)
                port_log("fallback: branch target %08x, PR %08x, SP %08x on CPU %d\n", tgt, x.pr, x.R[15], pid);
            fault(pc, op, "a branch outside work RAM");
            break;
        }
        if (k == K_CALL) {
            entering = 2;
            if (!g_pure) sat_trace_icall(tgt, x.R[15]);
            depth++;
            if (pon) {
                if (sat_ist_n[pid] >= 0 && sat_ist_n[pid] < SAT_IST_MAX) sat_ist[pid][sat_ist_n[pid]] = tgt;
                sat_ist_n[pid]++;
            }
        }
        pc = tgt;
    }
    if (root) slave_leave();
    if (pon) sat_ist_n[pid] = pn, sat_ist_base[pid] = pbase;
    c = sat_cpu_cur();
    for (int i = 1; i < 15; i++) c->r[i] = x.R[i]; /* r1..r3 handed on as exit registers, r8..r14 as shared state */
    if (row) row->steps += g_interpreted - i0;
    if (ftop) *ftop = (*ftop & ~2u) | had;
    return x.R[0];
}

u32 sat_interp(u32 entry, u32 top, const TcArgs *a, int stack_args)
{
    SatCpu *c = sat_cpu_cur();
    Ctx x;
    memset(&x, 0, sizeof x);
    for (int i = 0; i < 4; i++) x.R[i] = a->rlo[i], x.R[4 + i] = a->r[i];
    for (int i = 8; i < 15; i++) x.R[i] = c->r[i];
    x.R[15] = top;
    x.pr = SENT;
    if (stack_args)
        for (int i = 0; i < 8; i++) wr32(top + 4u * (u32)i, a->s[i]);
    return run_context(entry, x, SENT);
}

/* Resume the current frame without reconstructing it from call arguments. */
u32 sat_resume_sh2(u32 pc, u32 sr, u32 pr, u32 mach, u32 macl, const u32 regs[16])
{
    Ctx x = { { 0 }, pr, mach, macl, 0, 0 };
    memcpy(x.R, regs, sizeof x.R);
    set_sr(sr);
    return run_context(pc, x, sat_pr_in());
}

int sat_fallback_count(void) { return g_nfb; }

/* tc_steps (sat.h) when the k steps reach a quantum's end: as the interpreter counts them one by one, a spin at each
 * multiple of SAT_STEP_Q reached, except at the slot-th step (a branch's delay slot, counted unchecked: sat_interp's
 * `sat_steps++` after the slot). After a spin the count is read again: the other CPU may have counted during it. */
void sat_steps_slow(u32 k, u32 slot)
{
    while (k) {
        u32 lo = (u32)sat_steps & (SAT_STEP_Q - 1u), j = SAT_STEP_Q - lo;
        if (j > k) {
            sat_steps += k;
            return;
        }
        sat_steps += j;
        if (j != slot) tc_spin(); /* a frame of SH-2 time has passed */
        k -= j;
        slot = slot > j ? slot - j : 0u;
    }
}

void sat_steps_advance(fb_u64 n)
{
    while (n) {
        u32 k = n > SAT_STEP_Q ? SAT_STEP_Q : (u32)n;
        sat_steps_slow(k, 0u);
        n -= k;
    }
}

/* --fallback check: runs translated code's guest copy from the state the caller set up (sat_call.c has saved and restored
 * everything around it); *ok is 0 when the run left work RAM or could not finish here, so there is nothing to compare */
u32 sat_interp_pure(u32 entry, u32 top, const TcArgs *a, int *ok)
{
    fb_u64 s0 = sat_steps;
    int f0 = g_faults;
    u32 r, vbr = g_vbr;
    g_pure = 1, g_pure_bad = 0;
    r = sat_interp(entry, top, a, 1);
    *ok = !g_pure_bad;
    g_pure = 0, sat_steps = s0, g_faults = f0, g_vbr = vbr;
    return r;
}

void sat_fallback_report(void)
{
    u32 entries = 0;
    for (int i = 0; i < g_nfb; i++) entries += g_fb[i].entries;
    port_log("fallbacks: %d address(es), %u entries, %llu instructions interpreted, %d fault(s), %u return(s) past the caller%s\n", g_nfb,
             entries, g_interpreted, g_faults, g_past, sat_fallback_on ? "" : " (--fallback off)");
    if (sat_fallback_on == 2) sat_check_report();
    for (int i = 0; i < g_nfb; i++)
        port_log("fallback: %08x entries %u instructions %llu%s from %08x < %08x < %08x < %08x\n", g_fb[i].addr, g_fb[i].entries,
                 g_fb[i].steps, g_fb[i].nested ? " nested" : "", g_fb[i].chain[0], g_fb[i].chain[1], g_fb[i].chain[2], g_fb[i].chain[3]);
}
#include "sat_interp_resume.h"
#undef rd32
#undef rd16
#undef rd8
#undef wr32
#undef wr16
#undef wr8
