/* Interrupts: MSR[EE], PI's causes delivered to the OS's own handlers, and the decrementer.
 *
 * The judge form folds the MSR to a constant, so EE is the kit's: the SDK's OSDisableInterrupts, OSEnableInterrupts and
 * OSRestoreInterrupts are host roles (gc_port_form.os_role finds them by shape) that keep it here. An interrupt is taken
 * where the translated code can stop: at a call (gc_call.c polls here when a cause is set, and every 512 calls for the
 * clock) and in a spin loop (the port form puts gc_spin in every empty loop that waits on memory). Taking one calls the
 * C handler the OS's exception stub ends in (the stub in the exception table at 0x80003000 saves the registers and
 * branches to it: __OSDispatchInterruptHandler for external interrupts, the alarm's callback for the decrementer) with
 * the exception number and the current context, on the interrupted stack, with EE off. The handler's closing
 * OSLoadContext of that context is the return (gc_thread.c).
 *
 * A device's completion is raised a few hundred calls after the command that started it (gc_irq_raise_later): a
 * console's DVD read or SI transfer takes time, and the SDK's code may set its callback after starting the command.
 *
 * Nearest existing: targets/xbox360_ppc/port/runtime/xb_call.c (the Xbox 360 kit's interrupt-free guest threads); the
 * console's own exception path is what is mirrored here. */
#include "gc_rewind_internal.h"
#include <windows.h>
#include <setjmp.h>
#include <string.h>
#include "gc.h"
#include "base.h"
#include "host.h"
#include "play_stats.h"

#define DEFER_CALLS 256u
#define STORM 2000u

volatile u32 gc_irq_ready;
struct GcIrqFrame { jmp_buf resume; u32 ctx, exception; };
static GcIrqFrame *s_frame;
static int s_ee;
static u32 s_later;
static u64 s_later_due, s_dec_at;
static int s_dec_armed, s_dec_due;
static u32 s_taken[16], s_dec_taken, s_spins, s_sleeps, s_storm_mask, s_storm_n, s_storm_last, s_no_handler;

int gc_irq_enabled(void) { return s_ee; }
GcIrqFrame *gc_irq_frame(void) { return s_frame; }
void gc_irq_set_frame(GcIrqFrame *frame) { s_frame = frame; }

void gc_irq_return(u32 ctx)
{
    /* The decrementer handler uses OSLoadContext for early exits. External IRQs
       also use it when scheduling threads, where the fiber has its own continuation. */
    if (s_frame && s_frame->exception == 8u && s_frame->ctx == ctx) longjmp(s_frame->resume, 1);
}

void gc_irq_set_enabled(int on)
{
    s_ee = on != 0;
    if (s_ee) gc_irq_ready = 1;
}

void gc_irq_raise_later(u32 cause)
{
    if (!s_later) s_later_due = gc_call_count() + DEFER_CALLS;
    s_later |= cause;
    gc_irq_ready = 1;
}

/* A cause its device already acknowledged or masked (gc_irq_level found it off: the handler of the same line ran for
 * another of its causes, as AIDINT and ARINT share the DSP's, or the game polled and acknowledged SI): raised later it
 * would stay set with no handler to clear it, the OS would dispatch it before the line's other causes every time,
 * and the storm guard would mask the whole line (Skies' MusyX stopped with SI and the DSP masked together) */
void gc_irq_drop_later(u32 cause) { s_later &= ~cause; }

/* The C handler an exception stub ends in: its first unconditional branch (b, not bl) */
static u32 c_handler(u32 exc)
{
    u32 stub = rd32(0x80003000u + 4u * exc);
    const u8 *p = gc_ram(stub, 64u * 4u);
    if (!p) return 0;
    for (u32 i = 0; i < 64u; i++) {
        u32 w = (u32)p[4 * i] << 24 | (u32)p[4 * i + 1] << 16 | (u32)p[4 * i + 2] << 8 | p[4 * i + 3];
        if (w >> 26 == 18u && (w & 3u) == 0) {
            u32 d = w & 0x03FFFFFCu;
            return stub + 4u * i + (d & 0x02000000u ? d - 0x04000000u : d);
        }
    }
    return 0;
}

static int deliver(u32 exc)
{
    u32 ctx = rd32(0x800000D4u), h = c_handler(exc), sp = gc_sp;
    u32 depth = gc_call_depth();
    GcIrqFrame frame;
    TcArgs a;
    if (!h || !ctx) {
        if (s_no_handler++ < 4) port_log("irq: exception %u has no handler yet (stub %08x, context %08x)\n", exc, rd32(0x80003000u + 4u * exc), ctx);
        return 0;
    }
    s_ee = 0;
    frame.ctx = ctx;
    frame.exception = exc;
    s_frame = &frame;
    gc_thread_irq_context(ctx);
    memset(&a, 0, sizeof a);
    a.r[0] = exc;
    a.r[1] = ctx;
    gc_sp = sp - 8u; /* the stub's stwu r1,-8(r1) on the interrupted stack */
    /* OSLoadContext resumes the interrupted code, even if the handler has more C statements. */
    if (exc != 8u || setjmp(frame.resume) == 0) (void)tc_call(h, &a);
    gc_call_depth_set(depth);
    gc_sp = sp;
    s_frame = NULL;
    s_ee = 1;
    return 1;
}

static u32 pending(void)
{
    return gc_reg(0x3000u, 4) & gc_reg(0x3004u, 4) & 0x3FFFu & ~s_storm_mask;
}

static u64 deadline(void)
{
    u64 at = gc_vi_deadline(), ai = gc_ai_next_tb(), dvd = gc_dvd_deadline();
    if (ai < at) at = ai;
    if (dvd < at) at = dvd;
    if (s_dec_armed && (s64)(s_dec_at - at) < 0) at = s_dec_at;
    return at;
}

static u32 s_jumps, s_yields;

/* The host's sleeps while the guest waits. They are no part of a tick's work (play_stats_idle). */
static u64 s_idle_ticks;
u64 gc_idle_ticks(void) { return s_idle_ticks; }

static void idle_sleep(u64 us)
{
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    play_stats_idle(1);
    if (us) pace_sleep_us(us);
    else host_sleep_ms(0);
    play_stats_idle(0);
    QueryPerformanceCounter(&b);
    s_idle_ticks += (u64)(b.QuadPart - a.QuadPart);
}

/* A game that polls VIGetRetraceCount in a tight loop burns the core until the retrace. The host gives it up between two
 * polls instead, for a short while and never past the next device event: time runs as it would have, no clock moves
 * and nothing is delivered early. Live runs at normal speed only; a replay of a state counts the same polls. */
#define YIELD_MAX_US 500u
#define YIELD_EARLY_US 150u /* woken this long before the event: the last stretch spins, so it is taken on time */
static void poll_yield(void)
{
    if (!s_ee || s_frame || s_later || s_dec_due || pending() || !gc_call_getter_loop()) return;
    u32 pct = port_game_speed_paced();
    s64 left = (s64)(deadline() - gc_wall_time());
    if (left <= 0 || !pct) return;
    u64 us = (u64)left * 100000000u / ((u64)GC_TB_HZ * pct);
    if (us <= YIELD_EARLY_US + 50u) return;
    us -= YIELD_EARLY_US;
    idle_sleep(us < YIELD_MAX_US ? us : YIELD_MAX_US);
    s_yields++;
}

/* A busy wait can call SDK functions instead of using an empty loop.
 * At a regular call poll, move time only as far as the next device event.
 * Guest instructions, IRQ delivery and GX submission still run normally. */
static void poll_wait(void)
{
    if (!s_ee || s_frame || s_later || s_dec_due || pending() || !gc_call_repeating()) return;
    u64 now = gc_wall_time(), at = deadline();
    if ((s64)(at - now) > 0) {
        gc_timebase_advance(at - now);
        s_jumps++;
    }
}

/* A fixed-clock status loop can burn millions of calls waiting for a
 * device. Measure a whole repetition between two IRQ-enabled polls. Do
 * not cross the next periodic poll (every 512 calls) or device deadline.
 * The original dispatch path takes the interrupt and runs the next poll. */
static struct {
    u64 start, at;
    u32 period, key, phase;
    u64 calls;
    int block, enabled;
} probe;

static void fixed_wait(void)
{
    u32 phase = gc_poll_phase(), key;
    if (phase && !probe.period) return;
    if (s_frame || s_later || s_dec_due || pending()) {
        probe.period = 0;
        return;
    }
    u64 limit = ~0ull;
    int block;
    if (!phase) {
        u32 p = gc_status_period(&key, &limit, &block);
        if (!p || (p == 1 && !s_ee)) {
            probe.period = 0;
            return;
        }
        if (block) {
            /* A getter has no inner poll. Nested restores can also leave
             * EE off. Measure to the same position in both cycles. */
            u64 now = gc_fixed_now(), at = deadline(), calls = gc_call_count();
            u32 span = 512u * (p / (p & (0u - p)));
            if (probe.period == p && probe.block && probe.at == at && calls - probe.calls <= span) {
                if (calls - probe.calls < span) return;
                u64 step = now - probe.start;
                if (probe.key == key && probe.enabled == s_ee && step && at > now && at - now > step) {
                    gc_timebase_advance((at - now - 1u) / step * step);
                    s_jumps++;
                }
                probe.period = 0;
                return;
            }
            probe.start = now;
            probe.at = at;
            probe.key = key;
            probe.calls = calls;
            probe.enabled = s_ee;
        }
        probe.block = block;
        probe.period = p;
        probe.phase = 0;
        return;
    }
    if (probe.block) return;
    if (!s_ee) {
        probe.period = 0;
        return;
    }
    if (probe.phase && phase < probe.phase + probe.period) return;
    u32 p = probe.period;
    probe.period = 0;
    if (gc_status_period(&key, &limit, &block) != p || block) return;
    u64 now = gc_fixed_now(), at = deadline();
    if (limit < at) at = limit;
    if (!probe.phase) {
        probe.period = p;
        probe.phase = phase;
        probe.start = now;
        probe.at = at;
        probe.key = key;
        return;
    }
    if (phase != probe.phase + p || key != probe.key || at != probe.at || at <= now) return;
    u64 step = now - probe.start;
    if (!step) return;
    u64 count = (at - now - 1u) / step;
    u32 left = (511u - phase) / p;
    if (count > left) count = left;
    if (count > 1u) {
        --count; /* leave the final repetition to the guest */
        gc_poll_skip((u32)count * p);
        gc_timebase_advance(count * step);
        s_jumps++;
    }
}

/* 1 if an interrupt was taken */
int gc_irq_poll(void)
{
    u32 p;
    if (host_fixed_clock() && !gc_rewind_test_clock) fixed_wait();
    if (!gc_irq_ready && port_speed_rate() > 4u && !gc_state_busy() && !host_fixed_clock() && !gc_rewind_test_clock)
        poll_wait();
    else if (!gc_irq_ready && port_speed_rate() == 1u && !gc_state_busy() && !host_fixed_clock() && !gc_rewind_test_clock)
        poll_yield();
    gc_irq_ready = 0;
    if (s_later && gc_call_count() >= s_later_due) {
        u32 c = s_later;
        s_later = 0;
        gc_irq_raise(c);
    }
    if (s_later) gc_irq_ready = 1;
    /* A device poll before all four deadlines changes nothing. Keep the
     * interrupt lines and deferred callbacks live on every guest call. */
    if (gc_rewind_test_clock || host_fixed_clock() || gc_state_poll_due(deadline())) {
        gc_vi_update();
        gc_ai_update();
        if (s_dec_armed && (s64)(gc_timebase() - s_dec_at) >= 0) s_dec_armed = 0, s_dec_due = 1;
    }
    if (!s_ee || s_frame) return 0;
    if ((p = pending()) != 0) {
        unsigned long bit;
        _BitScanForward(&bit, p);
        s_taken[bit & 15u]++;
        if (!deliver(4u)) return 0;
        if (pending() == p && p == s_storm_last) { /* the handler did not clear it: an ack the kit does not answer */
            if (++s_storm_n >= STORM) {
                port_log("irq: cause %04x stays set after %u deliveries: masked (a device's acknowledge is not answered); DSPCSR %04x, "
                         "SICSR %08x, frame %u\n", p, STORM, gc_reg(0x500Au, 2), gc_reg(0x6434u, 4), gc_frame_number());
                s_storm_mask |= p;
            }
        } else {
            s_storm_n = 0;
        }
        s_storm_last = p;
        return 1;
    }
    if (s_dec_due) {
        s_dec_due = 0;
        s_dec_taken++;
        return deliver(8u);
    }
    return 0;
}

/* The body the port form gives an empty loop that waits on memory: take what is due, else wait for the next event */
void gc_spin(void)
{
    u64 now, at, wait_ms;
    u32 speed, pct;
    s_spins++;
    if (s_later) s_later_due = 0;
    if (gc_irq_poll() || !s_ee) return;
    if (gc_rewind_test_clock || host_fixed_clock()) {
        now = gc_timebase();
        at = gc_vi_next_tb();
        if (gc_ai_next_tb() < at) at = gc_ai_next_tb();
        if (s_dec_armed && (s64)(s_dec_at - at) < 0) at = s_dec_at;
        if ((s64)(at - now) > 0) gc_timebase_advance(at - now);
        return;
    }
    if (gc_state_busy()) return;
    now = gc_wall_time();
    at = deadline();
    speed = port_speed();
    if (speed == PORT_SPEED_FREE) {
        if ((s64)(at - now) > 0) gc_timebase_advance(at - now);
        return;
    }
    pct = speed == 1u ? port_game_speed_paced() : speed * 100u;
    wait_ms = (s64)(at - now) > 0 ? (at - now) * 100000u / (GC_TB_HZ * (u64)pct) : 0;
    if (wait_ms >= 2) {
        s_sleeps++;
        if (pct != 100u && wait_ms > 10u) wait_ms = 10u;
        idle_sleep((wait_ms - 1u) * 1000u);
        if (pct != 100u) gfx_pump_mine();
    } else {
        /* The nearest deadline now includes DVD. Avoid spinning on a
         * sub-millisecond remainder until the next interrupt. */
        if ((s64)(at - now) > (s64)(GC_TB_HZ / 1000000u) && pct == 100u) idle_sleep((at - now) * 1000000u / GC_TB_HZ);
        else idle_sleep(0);
    }
}

/* PPCMtdec / PPCMfdec: the decrementer counts down at the time base's rate; past zero it interrupts */
void gc_dec_set(u32 v)
{
    s_dec_at = gc_timebase() + (u64)(s64)(s32)v;
    s_dec_armed = 1;
    s_dec_due = 0;
    gc_irq_ready = 1;
}

u32 gc_dec_get(void) { return s_dec_armed ? (u32)(s_dec_at - gc_timebase()) : 0xFFFFFFFFu; }

void gc_irq_role(u32 role, const TcArgs *a, GcRet *o)
{
    int old = s_ee;
    o->kind = 1;
    o->r3 = (u32)old;
    switch (role) {
    case GC_ROLE_IRQ_OFF: s_ee = 0; break;
    case GC_ROLE_IRQ_ON: gc_irq_set_enabled(1); break;
    case GC_ROLE_IRQ_RESTORE:
        gc_irq_set_enabled(a->r[0] != 0);
        break;
    case GC_ROLE_MTDEC: gc_dec_set(a->r[0]); o->kind = 0; break;
    case GC_ROLE_MFDEC: o->r3 = gc_dec_get(); break;
    default: break;
    }
}

void gc_irq_report(void)
{
    static const char *const irq[14] = {"error", "reset", "DI", "SI", "EXI", "AI", "DSP", "MI", "VI", "PE token", "PE finish", "CP", "debug", "HSP"};
    char line[600];
    int n = sprintf_s(line, sizeof line, "irq taken:");
    for (unsigned i = 0; i < 14; i++)
        if (s_taken[i]) n += sprintf_s(line + n, sizeof line - n, " %s x%u", irq[i], s_taken[i]);
    sprintf_s(line + n, sizeof line - n, "; decrementer x%u; spins %u (%u slept); EE %d; handler active %d; masked %04x",
              s_dec_taken, s_spins, s_sleeps, s_ee, s_frame != NULL, s_storm_mask);
    port_log("%s\n", line);
    if (s_yields) port_log("irq: %u short sleeps in loops that poll the retrace count\n", s_yields);
    if (s_jumps) port_log("irq: %u status waits advanced toward the next deadline\n", s_jumps);
}

void gc_state_irq(GcState *s)
{
    GC_FIELD(probe);
    GC_FIELD(gc_irq_ready); GC_FIELD(s_frame); GC_FIELD(s_ee); GC_FIELD(s_later); GC_FIELD(s_later_due);
    GC_FIELD(s_dec_at); GC_FIELD(s_dec_armed); GC_FIELD(s_dec_due); GC_FIELD(s_storm_mask); GC_FIELD(s_storm_n);
    GC_FIELD(s_storm_last);
}
