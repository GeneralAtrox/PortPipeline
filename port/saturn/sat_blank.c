/* The vertical blanking period's two edges at their own times, and the SCU interrupts' delivery (sat_sys.c's clock calls
 * these at each safe point and wait).
 *
 * On the console VBlank-in comes as the beam leaves the last shown line (VCNT = 224, 240 or 256, TVMD's vertical
 * resolution) and VBlank-out as it reaches line 0 again, (total - shown) lines later: 39 of NTSC's 263 lines at 224 shown,
 * 2.5 ms. VDP1's frame change (the frame buffers' swap, an automatic draw, its end interrupt) comes at the first line's
 * horizontal blank after VBlank-out (Mednafen's VDP1_SetHBVB), so a manual change the VBlank-out handler asks for (FBCR
 * FCM and FCT) is made in that same change and its draw ends within the frame. The kit raised both interrupts and made
 * the change at VBlank-in, before any handler could ask: the change asked for waited a whole frame. Saturn Bomberman's
 * frame loop (0600b494) hands over in 0609da34 (sets 060bb92c; the VBlank-in handler's 0609da9c sees it, the VBlank-out
 * handler's 0609db80 asks for the change and clears it), then waits on 0600603c for its sprite-draw-end handler
 * (060074e8): each game frame waited one blank in each, never one blank in all, and the port took 4,292 blanks for the
 * console's 3,600 in attract mode (2026-12-05). Now VBlank-out is raised when its time comes (a safe point past it, or a
 * wait, sat_spin, that goes to it before the next blank) and the change follows once its handler has returned (at once
 * if the SCU masks it; at the latest with the next VBlank-in). The draw takes time on the console: its end interrupt
 * comes at the next safe point, not inside the change, so a game that clears its draw-end flag after the hand-over and
 * then waits for it sees it set. The raster agrees: VCNT is the shown lines' count at VBlank-in and TVSTAT's VBLANK bit
 * is set from VBlank-in to VBlank-out.
 *
 * A real-clock recording keeps where each VBlank-out came (the safe points since its VBlank-in: base/session_events.c,
 * CLOCK kind 5), and its replay raises it there; a recording made before (kind 1 kept, kind 5 not) replays with the two
 * together, as it was made. --det keeps them together (its blank is a count of safe points). `--vblank-out together` is the
 * old way, for side-by-side runs; a save state carries the pending VBlank-out in a block of its own (BLANK), and one
 * without it (older) has none pending.
 *
 * Nearest existing: sat_sys.c's own blank (sat_irq_poll), which this joins rather than copies: it decides when a blank is
 * due; this decides the edge that follows it, and delivers what is pending. */
#include <stdlib.h>
#include <string.h>
#include "sat.h"
#include "sat_cpu.h"
#include "sat_sys.h"
#include "sat_vdp.h"
#include "sat_wram.h"
#include "session.h"

enum { CK_BLANK = 1, CK_VBOUT = 5, CK_TIMER0 = 6 };
static int g_together, g_pending, g_change, g_out_taken, g_drawn, g_in_service[14], g_traced[14];
static long long g_at;
static u32 g_polls;

void sat_blank_option(const char *v) { g_together = v && !strcmp(v, "together"); }

/* the frame's lines and the shown ones; the old way's raster counted 313 lines from VBlank-in */
static u32 lines(u32 *shown)
{
    u32 tvmd = (u32)sat_v2_reg[0] << 8 | sat_v2_reg[1], v = (tvmd >> 4) & 3u;
    *shown = v == 0 ? 224u : v == 1 ? 240u : 256u;
    if (sat_blank_together()) return 313u;
    return sat_sys_hz() == 50u ? 313u : 263u;
}

/* the raster's line (and how far along it, 0..255), the frame's lines and the shown ones */
u32 sat_blank_line(u32 *along, u32 *total, u32 *shown)
{
    u32 line;
    *total = lines(shown);
    line = sat_scanline(*total, along); /* counted from VBlank-in */
    return sat_blank_together() ? line : (*shown + line) % *total;
}

/* VBlank-out with VBlank-in, as before: --vblank-out together, --det, or a replay of a recording made that way */
int sat_blank_together(void)
{
    return g_together || sat_sys_det() || (session_clock_replay(CK_BLANK) && !session_clock_replay(CK_VBOUT));
}

static void frame_change(void);

/* the display period starts: the interrupt, then VDP1's frame change once its handler has returned (change; the old
 * way made it in sat_vblank_in): sat_irq_deliver. A change made while the CPU still held VBlank-out off (inside the
 * VBlank-in handler, whose calls reach safe points) came before the handler asked for it, and its draw's end before the
 * game cleared its flag: Bomberman's movie stopped at blank 5,712 of a scripted run. */
static void raise_out(int change)
{
    g_pending = 0;
    sat_scu_raise(1u);
    g_change = change, g_out_taken = 0;
}

/* sat_sys.c, as it raises a VBlank-in (sat_vblank_in, then here): at is the blank's time on the machine's clock and
 * period a frame's, in its ticks */
void sat_blank_in(long long at, long long period)
{
    u32 shown, total = lines(&shown);
    if (g_pending) raise_out(1); /* a VBlank-out never reached (a run that did not wait): never two in-edges without one */
    if (g_change) frame_change(); /* nor a frame change: its handler never ran (the CPU held it off the whole frame) */
    sat_scu_raise(0u);
    if (sat_blank_together()) {
        raise_out(0); /* sat_vblank_in made the frame change */
        return;
    }
    g_pending = 1, g_polls = 0;
    g_at = at + period * (long long)(total - shown) / (long long)total;
}

/* SCU Timer 0 counts HBlank-in edges from VBlank-out. Only the interrupt's safe point is kept (the blanks, then the safe
 * points since the last), so real-clock replays need no stream of raster polls. */
static u32 frame_lines(void) { return sat_sys_hz() >= 55u ? 263u : 313u; }
static void timer0_reach(u32 count, u32 polls)
{
    u32 want_vb, want_poll;
    int match;
    if (sat_scu_timer0_compare() > frame_lines()) return;
    match = sat_scu_timer0_match(count);
    if (session_clock_peek(CK_TIMER0, 0, 0, &want_vb) && session_clock_peek(CK_TIMER0, 1, 0, &want_poll))
        match = want_vb == sat_vblank_count() && want_poll == polls;
    if (!match) return;
    if (sat_sys_clock_kept(CK_TIMER0)) {
        session_clock(CK_TIMER0, sat_vblank_count(), 0);
        session_clock(CK_TIMER0, polls, 0);
    }
    sat_scu_raise(3u);
}

/* sat_sys.c, at each safe point: into is the time since the last VBlank-in and period a frame's. The old way's VBlank-out
 * is at the frame boundary; at its own line the shown lines have passed at VBlank-in and the count starts again after the
 * blanking period. */
void sat_blank_timer0(long long into, long long period, u32 polls)
{
    u32 shown, total = frame_lines(), at = into <= 0 ? 0u : into >= period ? total : (u32)(into * total / period);
    if (!sat_blank_together()) {
        lines(&shown);
        if (g_pending) at = at + shown < total ? at + shown : total;
        else at = at > total - shown ? at - (total - shown) : 0u;
    }
    timer0_reach(at, polls);
}

/* sat_sys.c, at each safe point before it looks for the next blank: the VBlank-out once its time came, or in a replay of
 * a real-clock recording at its recorded safe point */
void sat_blank_poll(long long now, u32 polls)
{
    u32 want = 0;
    int counted;
    if (!g_pending) return;
    g_polls++;
    counted = session_clock_replay(CK_VBOUT);
    if (counted ? !session_clock_peek(CK_VBOUT, 0, 0, &want) || g_polls < want : now < g_at) return;
    if (sat_sys_clock_kept(CK_VBOUT)) session_clock(CK_VBOUT, g_polls, 0);
    timer0_reach(frame_lines(), polls); /* the frame's last lines, before VBlank-out clears the count */
    raise_out(1);
}

/* sat_spin: where a wait goes, the VBlank-out if it comes before the next blank; skip makes it due at once (a run that
 * does not wait), 1 if one was pending */
long long sat_blank_until(long long next) { return g_pending && g_at < next ? g_at : next; }
int sat_blank_skip(void)
{
    if (!g_pending) return 0;
    g_at = 0;
    return 1;
}

/* pending SCU interrupts the mask allows, the highest level first; a source whose handler runs is not delivered again
 * until it returns. --time-trace names each source's handler at its first delivery. */
static void deliver(void)
{
    static const u8 vec[14] = {0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d};
    static const u8 lvl[14] = {15, 14, 13, 12, 11, 10, 9, 8, 8, 6, 6, 5, 3, 2};
    for (;;) {
        u32 ready = sat_scu_deliverable(), best = 99, cur = (sat_sr() >> 4) & 15u, handler;
        for (u32 b = 0; b < 14; b++)
            if ((ready >> b) & 1u && !g_in_service[b] && (best == 99 || lvl[b] > lvl[best])) best = b;
        if (best == 99 || lvl[best] <= cur) return;
        handler = sat_peek32(0x06000000u + 4u * vec[best]);
        sat_scu_ack(best);
        if (sat_tt.on && !g_traced[best]++) port_log("time vb %u source %u's first delivery: handler %08x\n", sat_vblank_count(), best, handler);
        if (handler) {
            g_in_service[best] = 1;
            sat_call_here(handler, lvl[best]);
            g_in_service[best] = 0;
        }
        if (best == 1u) g_out_taken = 1;
    }
}

/* VDP1's frame change; its draw's end interrupt comes at the next safe point (sat_irq_deliver) */
static void frame_change(void)
{
    g_change = 0;
    g_drawn = sat_vdp_frame_change();
    if (sat_tt.on) port_log("time vb %u frame change after VBlank-out: %s\n", sat_vblank_count(), g_drawn ? "drew" : "no draw");
}
void sat_irq_deliver(void)
{
    u32 ims, ist;
    if (g_drawn) { /* the last frame change's draw ended: sprite draw end */
        g_drawn = 0, sat_scu_raise(13u);
        if (sat_tt.on) port_log("time vb %u draw end\n", sat_vblank_count());
    }
    deliver();
    sat_scu_state(&ims, &ist);
    if (g_change && (g_out_taken || (ims & 2u))) frame_change(); /* its handler returned, or the SCU masks it: none comes */
}

/* a save state: the pending VBlank-out, frame change and draw end, the VBlank-out's time from now in microseconds and
 * the safe points since its VBlank-in */
void sat_blank_state(SatSt *io)
{
    long long now = sat_sys_now(), f = sat_sys_qpf(), in_us = g_pending ? (g_at - now) * 1000000 / f : 0;
    u32 pending = (u32)g_pending | (u32)g_change << 1 | (u32)g_drawn << 2 | (u32)g_out_taken << 3;
    sat_st(io, &pending, 4), sat_st(io, &g_polls, 4), sat_st(io, &in_us, 8);
    if (!sat_st_loading(io)) return;
    g_pending = pending & 1u, g_change = (pending >> 1) & 1u, g_drawn = (pending >> 2) & 1u, g_out_taken = (pending >> 3) & 1u;
    g_at = sat_sys_now() + in_us * f / 1000000;
}
void sat_blank_loaded(int had_block)
{
    memset(g_in_service, 0, sizeof g_in_service);
    if (!had_block) g_pending = 0, g_change = 0, g_drawn = 0;
}

/* --time-trace on: a line per vertical blank with what drives the fixed clock's blanks (sat_sys.c sat_irq_poll: a spin is
 * a blank at once; the call count's, bus reads' and wait hints' polls count towards one), so two runs can be lined up and
 * the first blank whose time differs found */
SatTimeTrace sat_tt; /* sat_call.c counts the polls and spins */
/* "on", or "calls:VB": also a line per counted call (its target and return address) in blank VB */
void sat_time_trace_option(const char *v)
{
    sat_tt.on = v && (!strcmp(v, "on") || !strncmp(v, "calls:", 6));
    if (sat_tt.on) sat_rd_mask = 0; /* every read in the ring: the trace names the last one */
    sat_tt.calls_vb = v && !strncmp(v, "calls:", 6) ? (u32)strtoul(v + 6, NULL, 10) : 0u;
}
/* the master's running function (0) and its caller (1): where the clock's safe point that brought a blank was */
u32 sat_tt_fn(int up)
{
    const SatCpu *m = &g_cpu[MASTER];
    return m->depth > up && m->depth <= 512 ? m->stack[m->depth - 1 - up] : 0u;
}
void sat_time_trace_vb(void)
{
    u32 polls;
    int spun;
    if (!sat_tt.on) return;
    sat_sys_blank_why(&polls, &spun); /* what brought this blank: a wait (the function waiting, its caller) or the clock's safe points */
    port_log("time vb %u steps %llu calls %u %u reads %u spins %u callpolls %u hints %u busy %u by %s %08x %08x polls %u read %08x\n",
             sat_vblank_count(), (unsigned long long)sat_steps, g_cpu[MASTER].calls, g_cpu[SLAVE].calls, sat_mem_reads(), sat_tt.spin,
             sat_tt.callpoll, sat_tt.hint, sat_tt.busy, spun ? "spin" : "clock", spun ? sat_tt.spin_fn[0] : sat_tt_fn(0), spun ? sat_tt.spin_fn[1] : sat_tt_fn(1),
             polls, sat_rd_ring[(sat_rd_n - 1u) & 7u]);
}
