/* The pace check on the original Xbox, and two switches it needs, private to xbp_main.c (one translation unit, so the
 * generator's unit list is unchanged). All three are off by default and nothing here runs when they are off.
 *
 * Recorder (--pace-record): every draw (programmable and fixed-function draws in xbp_d3d_vsh.c, fixed-function
 * vertex buffers in xbp_d3d_draw.c, push-buffer draws in xbp_d3d_push_vtx.c) hands 48 of its object-space positions
 * and the clip positions the CPU vertex path made of them to pace_rec_draw, which finds the main scene's camera
 * (pace_rec.c). For a vertex program the position is whichever input one matrix maps to the clip positions. The fast
 * batched submit and the GPU vertex path are bypassed while it records, so the CPU path materialises the vertices. A
 * row is written at every Swap: the tick, the vertical blank, the guest clock, the watched game words and the camera.
 *
 * --xbox-det-pace on: under --xbox-deterministic the game thread used to go straight on at Swap, so a loader thread
 * that waits on short timeouts only ran when the game thread's slices expired: MechAssault's mission load took about
 * 7,000 frames there against a few hundred on the real clock. With it on, Present waits for its slot on the virtual
 * clock as it does on the real one (xbp_pace_guest): the other threads run until 1 ms before the slot, idle time is
 * added to the virtual clock by the scheduler, and the frame's ticks end at the slot instead of adding blanks on top.
 *
 * --xbox-sixty on: game.json tick_rate.pokes names, per title, a guest byte the title's own code reads to choose its frame lock; the
 * kit writes it at the entry of the named function, so the title takes its own unlocked path (the kit then paces
 * IMMEDIATE at one blank). A title with no row is unchanged and says so in the log.
 *
 * --xbox-ms-carry on: a title that hands its world a whole-millisecond step made by truncating its frame time loses the
 * fraction every tick, and loses more at a higher tick rate (MechAssault: 16 of 16.75 ms at 60, 33 of 33.5 at 30, so
 * the world runs 3 % slower at 60). After the named function the kit rewrites the step as the change in the title's
 * own whole-millisecond total, which carries the fraction to the next tick. Off by default; it changes results.
 *
 * --xbox-rate-toggle on: both of the above become one live switch (xbp_rate_toggle.h). The title starts at its original
 * rate (or at 60 with --xbox-sixty on) and a key flips it at the next tick boundary. Off: nothing here changes.
 *
 * --xbox-sixty-from FRAME: --xbox-sixty from that tick on, so a run at 60 forks from one at the original rate: up to
 * FRAME the two are the same run (the rate census checks the memory hash there). At FRAME the device's interval
 * becomes IMMEDIATE, as the title's own switch makes it at boot.
 * --rate-census ..., --word-watch ...: the base's rate census and word watch (port/base/rate_census.h) over guest
 * memory, on the guest clock. */
#include "xbp_pace.h"
#include "xbp_hook.h"
#include "rate_census.h"
#include "xbp_native_c.h" /* generated beside the objects (tools/xbp_native_c.py) */

int xbp_det_pace, xbp_sixty;
u64 xbp_pace_ms;
static u64 s_det_base; /* the virtual time of the last tick boundary, --xbox-det-pace */

#include "xbp_rate.h"
typedef XbpRatePoke SixtyPoke;
static int xbp_ms_carry;
static u32 s_sixty_from;
static u32 s_carry_prev;
static int s_rate_on; /* the doubled rate is what is running now (xbp_rate_toggle.h decides, at tick boundaries) */

static void carry_post(XbCpu *c, u32 addr, void *ctx)
{
    const XbpRateWord *p = (const XbpRateWord *)ctx;
    u32 total = rd32(p->b);
    (void)c, (void)addr;
    /* The total is followed every tick, so the first doubled tick after a flip gets exactly the whole ms since the last
     * one; at the original rate the title's own truncated step stands (unless --xbox-ms-carry on asks for it always). */
    if ((s_rate_on || xbp_ms_carry) && s_carry_prev && total >= s_carry_prev && total - s_carry_prev < 1000u)
        wr32(p->a, total - s_carry_prev);
    s_carry_prev = total;
}

static void carry_install(void)
{
    static int done;
    u32 n = 0;
    if (done++) return;
    for (u32 i = 0; i < xbp_rate_carry_n; i++)
#ifdef XBP_NATIVE_C
        if (!xbp_rate_carry[i].fn) port_log("xbox: ms carry: compiled in (%s)\n", xbp_rate_carry[i].why);
        else
#endif
        if (xbp_hook_add(0x43415259u, xbp_rate_carry[i].fn, NULL, carry_post, NULL, (void *)&xbp_rate_carry[i])) n++;
    port_log("xbox: ms carry: %u step%s carried%s\n", n, n == 1 ? "" : "s", n ? "" : " (none in game.json tick_rate)");
}

#include "xbp_rate_toggle.h"
#include "xbp_readout.h"

static void sixty_pre(XbCpu *c, u32 addr, void *ctx)
{
    const SixtyPoke *p = (const SixtyPoke *)ctx;
    u32 at = p->at == XBP_AT_ABS ? p->off : (p->at == XBP_AT_ECX ? c->ecx : rd32(c->esp + p->arg)) + p->off;
    (void)addr;
    if (xbp_frame_number() < s_sixty_from) return;
    if (!rate_seen(p, at)) return; /* the original rate: the title's own value stands */
    if (p->size == 1u) wr8(at, (u8)p->value);
    else wr32(at, p->value);
}

#ifdef XBP_NATIVE_C
/* xbp_rate.h: sixty_pre for a native function. The byte itself is written, since other code of the title reads it too. */
void xbp_rate_poke(u32 row, u32 at)
{
    const SixtyPoke *p = &xbp_rate_pokes[row];
    if (row >= xbp_rate_pokes_n) xbp_stop("tick rate", "native C names a poke row that game.json does not have", row);
    if ((!xbp_rate_hz && s_rate_force < 0) || xbp_frame_number() < s_sixty_from || !rate_seen(p, at)) return;
    if (p->size == 1u) wr8(at, (u8)p->value);
    else wr32(at, p->value);
}
#endif

static void sixty_install(void)
{
    static int done;
    u32 n = 0;
    if (done++) return;
    for (u32 i = 0; i < xbp_rate_pokes_n; i++) {
        const SixtyPoke *p = &xbp_rate_pokes[i];
#ifdef XBP_NATIVE_C
        if (!p->fn) continue; /* native C writes it itself */
#endif
        if (xbp_hook_add(0x53495854u, p->fn, sixty_pre, NULL, NULL, (void *)p)) n++;
        else port_log("xbox: tick rate: cannot hook %08x (%s)\n", p->fn, p->why);
    }
    port_log("xbox: tick rate: %u of the title's own frame-lock switches hooked\n", n);
}

/* --xbox-call-log ADDR[,ADDR..] (a test aid, default off): each named guest function's calls are counted and its first 12
 * calls logged with the tick and this (ecx) and esi, so a run can find an object to watch (--pace-watch); counts every 600
 * ticks. */
static struct { u32 fn, n; } s_calls[8];
static u32 s_calls_n;
static void call_pre(XbCpu *c, u32 addr, void *ctx)
{
    u32 i = (u32)(uintptr_t)ctx;
    (void)addr;
    if (s_calls[i].n++ < 12u)
        port_log("xbox: call %08x #%u at tick %u: ecx %08x esi %08x\n", s_calls[i].fn, s_calls[i].n, xbp_frame_number() + 1u, c->ecx, c->esi);
}
static void call_log_tick(u32 frame)
{
    for (u32 i = 0; frame % 600u == 0u && i < s_calls_n; i++)
        port_log("xbox: call %08x: %u calls by tick %u\n", s_calls[i].fn, s_calls[i].n, frame);
}
static int call_log_option(const char *arg, const char *value)
{
    if (strcmp(arg, "--xbox-call-log")) return 0;
    for (const char *s = value; *s && s_calls_n < 8u; s++) {
        s_calls[s_calls_n].fn = (u32)strtoul(s, (char **)&s, 16);
        if (xbp_hook_add(0x43414c4cu, s_calls[s_calls_n].fn, call_pre, NULL, NULL, (void *)(uintptr_t)s_calls_n)) s_calls_n++;
        if (!*s) break;
    }
    return 2;
}

static int read_guest(u32 addr, void *dst, u32 size)
{
    const u8 *p = xbp_ram(addr, size);
    if (!p) return 0;
    memcpy(dst, p, size);
    return 1;
}

static u8 *watch_host(u32 addr) { return xbp_ram(addr, 4u); }

int xbp_pace_option(const char *arg, const char *value)
{
    int used = pace_rec_option(arg, value);
    if (!used && (used = rate_census_option(arg, value)) != 0) {
        word_watch_resolver(watch_host);
        return used;
    }
    if (used) {
        pace_rec_reader(read_guest);
        return used;
    }
    if (!value) return 0;
    if (!strcmp(arg, "--xbox-det-pace")) xbp_det_pace = !strcmp(value, "on");
    else if ((used = rate_option(arg, value)) != 0 || (used = readout_option(arg, value)) != 0 ||
             (used = call_log_option(arg, value)) != 0) return used;
    else if (!strcmp(arg, "--xbox-sixty")) {
        xbp_sixty = !strcmp(value, "on"), s_rate_force = xbp_sixty;
    } else if (!strcmp(arg, "--xbox-sixty-from")) {
        s_sixty_from = (u32)strtoul(value, NULL, 0);
        if (s_sixty_from) xbp_sixty = 1, s_rate_force = 1;
    } else if (!strcmp(arg, "--xbox-ms-carry")) {
        xbp_ms_carry = !strcmp(value, "on");
    } else return 0;
    return 2;
}

void xbp_pace_vsh(const XbpVsh *sh, const u8 *const *base, const u32 *stride, const u16 *vertex, const void *hv, u32 n)
{
    const XbpHv *out = (const XbpHv *)hv;
    float pos[PACE_SAMPLES][3], clip[PACE_SAMPLES][4], best_pos[PACE_SAMPLES][3];
    double best = 2.0;
    u32 m = n < PACE_SAMPLES ? n : PACE_SAMPLES;
    if (n < 5u) return;
    for (u32 j = 0; j < m; j++) memcpy(clip[j], out[(u64)j * n / m].p, sizeof clip[j]);
    for (u32 k = 0; k < 16u; k++) { /* the position is whichever input one matrix maps to the clip positions */
        if (!sh->in[k].used || !base[k]) continue;
        for (u32 j = 0; j < m; j++) {
            u32 i = (u32)((u64)j * n / m);
            f32x v[4] = {0, 0, 0, 1};
            xbp_vsh_fetch(sh->in[k].type, base[k] + (size_t)(vertex ? vertex[i] : i) * stride[k] + sh->in[k].offset, v);
            memcpy(pos[j], v, sizeof pos[j]);
        }
        double r = pace_rec_residual((const float(*)[3])pos, (const float(*)[4])clip, m);
        if (r < best) best = r, memcpy(best_pos, pos, sizeof pos);
    }
    if (best < 2.0) pace_rec_draw((const float(*)[3])best_pos, (const float(*)[4])clip, m);
}

void xbp_pace_fvf(const u8 *src, u32 stride, const XbpHv *hv, u32 n)
{
    float pos[PACE_SAMPLES][3], clip[PACE_SAMPLES][4];
    u32 m = n < PACE_SAMPLES ? n : PACE_SAMPLES;
    if (!pace_rec_on || n < 5u) return;
    for (u32 j = 0; j < m; j++) {
        u32 i = (u32)((u64)j * n / m);
        memcpy(pos[j], src + (size_t)i * stride, sizeof pos[j]), memcpy(clip[j], hv[i].p, sizeof clip[j]);
    }
    pace_rec_draw((const float(*)[3])pos, (const float(*)[4])clip, m);
}

static void xbp_pace_frame(u32 frame)
{
    call_log_tick(frame);
    double ms = host_fixed_clock() ? (double)*host_virt_ptr() * 1000.0 / VIRT_HZ : (double)host_ticks(1000000u) / 1000.0;
    if (s_sixty_from && frame == s_sixty_from) {
        g_xd.presentation_interval = 0x80000000u; /* D3DPRESENT_INTERVAL_IMMEDIATE */
        port_log("xbox: --xbox-sixty-from: 60 ticks from frame %u (clock %.3f ms)\n", frame, ms);
    }
    if (rate_census_on || word_watch_on) {
        if (!rate_census_has_memory()) rate_census_memory(0u, xbp_mem, 2u * (u32)XBP_RAM_SIZE);
        rate_census_tick(frame, ms);
        word_watch_tick(frame);
    }
    if (!pace_rec_on) return;
    const f32x *view = g_xd.xf[0]; /* D3DMATRIX rows: the camera's z axis in the world is the third column */
    float fwd[3] = {view[2], view[6], view[10]};
    pace_rec_frame(frame, port_vblank_count(), ms, fwd);
}

static void xbp_pace_guest(u32 blanks) /* real clock: other guest threads run until one millisecond before the slot */
{
    u64 now = xbp_now_ms(), wake = xbp_pace_ms + xbp_span(xbp_frame_number(), 1000u, xbp_pace_hz, blanks) - 1u;
    if (xbp_pace_ms && now < wake) xbp_thread_pace(wake);
    xbp_pace_ms = xbp_now_ms();
}

static u64 det_boundary(u32 blanks)
{
    u32 hz = port_sim_hz();
    return xbp_boundary(xbp_slot(s_det_base, VIRT_HZ, hz) + blanks, VIRT_HZ, hz);
}

/* --xbox-det-pace: the same wait on the virtual clock. A load's replay waits too: the wait lets other guest threads run
 * (MechAssault's boot copy to its Z: cache), so skipping it moved their hard disk events to a later tick. */
static void xbp_pace_guest_det(u32 blanks)
{
    if (!xbp_det_pace || !xbp_deterministic_clock || xbp_net_active() || !s_det_base) return;
    u64 wake = det_boundary(blanks) / (VIRT_HZ / 1000u) - 1u;
    if (xbp_now_ms() < wake) xbp_thread_pace(wake);
}

static int xbp_pace_tick_det(u32 blanks) /* the frame's ticks end at its slot; a late frame ends at the next boundary */
{
    if (!xbp_det_pace || !xbp_deterministic_clock) return 0;
    u64 *virt = host_virt_ptr(), end = det_boundary(blanks);
    if (!s_det_base) for (u32 i = 0; i < blanks; i++) host_virt_to_tick();
    else if (*virt >= end) host_virt_to_tick();
    else while (*virt < end) host_virt_to_tick();
    s_det_base = *virt;
    return 1;
}

/* A title that waits for the blank itself has passed this picture's slot before it swaps. The replay clock then stays, as
 * Swap does not wait on the real clock either; going on to the next slot gave such a picture two. The original rate keeps
 * the old steps, so its recordings stay the same. */
static int xbp_pace_tick_passed(void)
{
    if (!s_rate_on && xbp_pace_hz == 60u) return 0;
    if (host_tick_phase(0) < 65536u) return 0;
    host_virt_restore(*host_virt_ptr());
    return 1;
}

#ifdef XBP_NATIVE_C
static void native_c_start(void) /* the title's own C, already in the call table: before its first guest call */
{
    port_log("native_c: %u compiled native functions\n", XBP_NATIVE_C);
    xbp_native_c_init();
}
#else
#define native_c_start() ((void)0)
#endif

static void rw_virt(RwState *s) /* with the last blank, which xbp_pace_tick_passed reads */
{
    RW(*host_virt_ptr());
    if (s->load) host_virt_restore(*host_virt_ptr());
}

static void rw_pace(RwState *s)
{
    RW(xbp_pace_ms);
    if (xbp_det_pace) RW(s_det_base);
    if (xbp_ms_carry || xbp_rate_carry_n) RW(s_carry_prev);
    if (xbp_rate_holds_n) RW(s_hold_kept);
    if (xbp_rate_hz || s_rate_force >= 0) { /* the mode belongs to the machine: a restore brings back the pokes' mode */
        RW(s_rate_on); RW(s_rate_init); RW(s_rate_poke); RW(s_hold_real); RW(s_hold_depth); RW(s_hold_wrote);
        RW(s_rate_flips); RW(s_rate_blanks_orig); /* xbp_rate_blanks paces by them: a replay from boot starts unflipped */
        if (s->load) rate_mode(s_rate_on);
    }
}
