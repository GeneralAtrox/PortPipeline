/* The double tick rate (private to xbp_pace_kit.h, so xbp_main.c is still one unit). A title's game.json "tick_rate"
 * (tools/xbp_rate_cfg.py, xbp_rate.h) gives its facts; without one nothing here runs and no hook is added.
 *
 * - The setting: the base's option "tick-rate" (Game > Tick rate: Original / Double), saved in the settings file,
 *   applied at the game's next pad read and recorded there, so a replay flips at the same tick. A play run starts at the
 *   title's default; checks, scripted runs and replays of recordings without the note run the original rate. Overrides:
 *   --tick-rate original|double (the base's flag), --xbox-sixty on (doubled from the start), --xbox-sixty-from FRAME.
 * - --sim-hz HZ above the original rate is the doubled rate for the run: it starts there, and F7 or the menu flips between
 *   it and the original. --sim-hz at the original rate pins the run to it (F7 off).
 * - F7 flips the setting (the same recorded pick as the menu, and saved); a game whose own keyboard layout takes F7
 *   keeps it (host_console_key). --xbox-rate-toggle-at T[,T..] flips at those ticks in a scripted test (never real input).
 * - When: a flip happens at a tick boundary (xbp_rate_tick from xbp_tick_end), so a tick runs wholly in one mode.
 * - Doubled: the title's own frame-lock bytes (pokes) are written; each Swap is paced at the doubled rate: one blank for a
 *   60 tick result, one high-rate interval at 120 or 144; the whole-ms carry
 *   runs; hold words read on the original rate's grid inside their functions; the guest's QueryPerformanceCounter and
 *   rdtsc move in microseconds instead of whole ms (a 120 tick title measuring 8 or 9 ms steps would gain time).
 * - Shown: host_notice ("60 ticks a second"), the game log, and per flip the frame times of the stretch that ended. */
#ifndef XBP_RATE_TOGGLE_H
#define XBP_RATE_TOGGLE_H
#include "game_log.h"
#include "rate_options.h"
void host_notice(const char *utf8);
extern int (*host_console_key)(int scancode, int down);
static void sixty_install(void);
static void stretch_end(void);
static int kit_key(int scancode, int down);
static int s_keys;
int xbp_rate_fine; /* xbp_libc.c / xbp_cpu.c: the guest's counters in microseconds while doubled */
u64 rw_clock_us(void);
u64 xbp_now_us(void) { return xbp_state_active > 0 && !xbp_deterministic_clock ? xbp_now_ms() * 1000u : rw_clock_us(); }

enum { RATE_KEY = 64 /* SDL_SCANCODE_F7 */, RATE_POKES = 8, RATE_HOLDS = 16 };
static volatile LONG s_rate_req;
static u32 s_rate_at[32], s_rate_at_n, s_rate_flips, s_rate_blanks_orig;
static int s_holds_off; /* --xbox-rate-holds off (a test aid): the doubled rate without its hold words */
static int s_rate_force = -1, s_rate_init; /* --xbox-sixty / --xbox-rate-toggle-at: the mode asked, -1 none */
static u64 s_rate_t0;
static u32 s_hold_kept[RATE_HOLDS], s_hold_real[RATE_HOLDS], s_hold_depth[RATE_HOLDS], s_hold_wrote[RATE_HOLDS];
static struct { const void *poke; u32 at, orig; } s_rate_poke[RATE_POKES];

static u32 s_explicit_hz;
#include "sim_rate.h"
u32 xbp_native_hz(void) { return XBP_NATIVE_HZ; }
static int rate_pinned(void) { return s_explicit_hz && s_explicit_hz <= xbp_native_hz(); }
/* What --sim-hz takes: the title's original rate and the shared rates above it, 0 last. A title without a tick_rate
 * setting does not say whether it is a 30 or a 60 game, so it keeps both. */
const u32 *xbp_sim_rates(void)
{
    return xbp_rate_choices;
}
u32 xbp_room_hz(int high)
{
    if (s_explicit_hz && (high || rate_pinned())) return s_explicit_hz;
    return high && xbp_rate_hz ? xbp_rate_hz : xbp_native_hz();
}
u32 xbp_sim_hz(void) { return xbp_room_hz(s_rate_on); }

float xbp_sim_scale(void) { return (float)xbp_native_hz() / (float)xbp_sim_hz(); }
/* s_frames is already in the rewind stream. */
u32 xbp_sim_subtick(void) { return port_sim_subtick(xbp_frame_number(), xbp_native_hz(), xbp_sim_hz()); }

static int rate_want(void)
{
    if (xbp_net_active()) return xbp_net_doubled();
    if (rate_pinned()) return 0;
    if (s_sixty_from && xbp_frame_number() < s_sixty_from) return 0;
    if (s_rate_force >= 0) return s_rate_force;
    return xbp_rate_hz && port_option("tick-rate") == 1;
}

int xbp_rate_taped(void) { return xbp_rate_hz || s_rate_force >= 0; } /* xbp_state.c: the tape holds the mode */
/* The mode is an observation on the state tape: a load's replay runs each tick in the mode it was recorded in, whatever
 * F7, the menu or --xbox-sixty say now; the tick after a load takes the player's current setting (a flip, as F7 does). */
static int rate_taped(void)
{
    int w = rate_want();
    xbp_state_event(&w, sizeof w);
    return w;
}

static void rate_mode(int on)
{
    s_rate_on = on;
    /* Legacy original uses the device's own one/two-blank interval. */
    xbp_pace_hz = rate_pinned() || on ? xbp_sim_hz() : 60u;
    port_rates.sim_hz = xbp_pace_hz;
    xbp_rate_fine = on;
}

static int between(u32 frame)
{
    return port_sim_subtick(frame, xbp_native_hz(), xbp_sim_hz()) != 0;
}

int xbp_rate_doubled(void)
{
    if (!xbp_rate_hz && s_rate_force < 0) return 0;
    if (!s_rate_init) s_rate_init = 1, rate_mode(rate_taped()); /* as in rate_seen */
    return s_rate_on;
}

int xbp_rate_for_room(void) { return s_rate_init ? xbp_rate_doubled() : rate_want(); }

#ifdef XBP_NATIVE_C
int xbp_rate_between(void) { return xbp_rate_doubled() && between(xbp_frame_number() + 1u); }
int xbp_rate_carried(void) { return xbp_rate_doubled() || xbp_ms_carry; }

int xbp_rate_held(u32 word, u32 *value)
{
    if (s_holds_off || !xbp_rate_between()) return 0;
    for (u32 i = 0; i < xbp_rate_holds_n && i < RATE_HOLDS; i++)
        if (xbp_rate_holds[i].a == word) return *value = s_hold_kept[i], 1;
    return 0;
}
#endif

/* Remembers where a poke lands and the title's own value there; returns 1 when the doubled mode should write it now. */
static int rate_seen(const void *poke, u32 at)
{
    if (!s_rate_init) s_rate_init = 1, rate_mode(rate_taped()); /* the title's boot code: the start's mode */
    for (u32 i = 0; i < RATE_POKES; i++) {
        if (s_rate_poke[i].poke && s_rate_poke[i].poke != poke) continue;
        if (!s_rate_poke[i].poke || s_rate_poke[i].at != at) {
            const SixtyPoke *p = (const SixtyPoke *)poke;
            s_rate_poke[i].poke = poke, s_rate_poke[i].at = at;
            s_rate_poke[i].orig = p->size == 1u ? rd8(at) : rd32(at);
            if (s_rate_poke[i].orig == p->value) s_rate_poke[i].orig = p->value ^ 1u; /* met in the doubled mode */
        }
        break;
    }
    return s_rate_on;
}

static void rate_apply(void) /* the bytes the title reads between calls follow the mode at once */
{
    for (u32 i = 0; i < RATE_POKES && s_rate_poke[i].poke; i++) {
        const SixtyPoke *p = (const SixtyPoke *)s_rate_poke[i].poke;
        u32 at = s_rate_poke[i].at, now = p->size == 1u ? rd8(at) : rd32(at);
        u32 want = s_rate_on ? p->value : (now == p->value ? s_rate_poke[i].orig : now);
        if (p->size == 1u) wr8(at, (u8)want);
        else wr32(at, want);
    }
}

/* hold: inside fn, while doubled, on a tick between two of the original rate's, the word reads as it stood at the end of
 * the last tick on that grid (even ticks), so a strict "elapsed > interval" test rounds up as it did at the original rate */
static void hold_pre(XbCpu *c, u32 addr, void *ctx)
{
    u32 i = (u32)((const XbpRateWord *)ctx - xbp_rate_holds), w = xbp_rate_holds[i].a;
    (void)c, (void)addr;
    if (s_hold_depth[i]++ || !s_rate_on || !between(xbp_frame_number() + 1u)) { s_hold_wrote[i] = s_hold_depth[i] == 1u ? 0u : s_hold_wrote[i]; return; }
    s_hold_real[i] = rd32(w), s_hold_wrote[i] = 1u;
    wr32(w, s_hold_kept[i]);
}

static void hold_post(XbCpu *c, u32 addr, void *ctx)
{
    u32 i = (u32)((const XbpRateWord *)ctx - xbp_rate_holds);
    (void)c, (void)addr;
    if (!s_hold_depth[i] || --s_hold_depth[i]) return;
    if (s_hold_wrote[i] && rd32(xbp_rate_holds[i].a) == s_hold_kept[i]) wr32(xbp_rate_holds[i].a, s_hold_real[i]);
    s_hold_wrote[i] = 0u;
}

static void rate_flip_key(void) /* F7: the menu's own pick, so it is recorded, applied at the next pad read and saved */
{
    unsigned n = 0;
    const PortMenuItem *m = port_options_menu(&n);
    for (unsigned i = 0; i < n; i++)
        if (m[i].setting && !strcmp(m[i].setting, "tick-rate")) {
            int v = !m[i].get();
            m[i].set(v);
            port_setting_set("tick-rate", v ? "double" : "original");
            return;
        }
}

static int rate_key(int scancode, int down)
{
    if (rate_pinned() || scancode != RATE_KEY) return 0;
    if (down) {
        InterlockedExchange(&s_rate_req, 1);
        game_log_line("shortcut: F7 (tick rate)");
    }
    return 1;
}

static u32 xbp_rate_blanks(u32 blanks) /* the slot a Swap is paced to, in device intervals */
{
    if (rate_pinned()) return 1u;
    if (!xbp_rate_hz && s_rate_force < 0) return blanks;
    if (s_rate_on) return 1u;
    if (blanks > 1u && !s_rate_flips) s_rate_blanks_orig = blanks; /* the title's own interval, before any flip */
    /* Only a poked frame lock leaves the title on one blank after a flip back. Without pokes the interval is its own:
     * Phantom Crash runs its menus at 60 and its battles at 30, and waits for the second blank itself. */
    if (!s_rate_flips || !xbp_rate_pokes_n || xbp_native_hz() != 30u) return blanks;
    return blanks > 1u ? blanks : s_rate_blanks_orig ? s_rate_blanks_orig : 2u;
}

static int s_repeat = -1;
static u32 s_repeats, s_repeats_refused;
void present_show(void);
int gfx_can_show(void);
unsigned extra_fps(void);
static void xbp_swap_nap(u64 now, u64 due, u64 span, u64 wait) /* the swap clock's us; span: the slot's length */
{
    static u64 s_prev;
    static u32 s_done;
    unsigned cap = extra_fps();
    u64 step = cap ? 1000000u / cap : 1000u, prev = due - span, at;
    if ((s_repeat >= 0 ? s_repeat : (xbp_rate_hz != 0 && !s_rate_on)) && span > step + step / 2u && port_speed() == 1u && !xbp_state_loading) {
        if (prev != s_prev) s_prev = prev, s_done = 0;
        at = prev + (u64)(s_done + 1u) * step;
        if (now >= at && due - now > step / 2u) {
            if (gfx_can_show()) present_show(), s_repeats++;
            else s_repeats_refused++;
            s_done = (u32)((now - prev) / step);
            at = prev + (u64)(s_done + 1u) * step;
        }
        if (at > now && at - now < wait) wait = at - now;
    }
    /* A 30 Hz slot can still have many milliseconds left after a
     * repeat. Recheck the swap clock every millisecond at any cap. */
    if (span >= 33333u && wait > 1000u) wait = 1000u;
    pace_nap_until(host_ticks(1000000u) + wait, 0);
}

static u32 rate_game_ms(void) { return xbp_rate_carry_n ? rd32(xbp_rate_carry[0].b) : 0u; }

/* A skip is a transition, not play: a tick in which the title's own clock (game.json ms_carry total) moves on by at least
 * 1 s and by at least 4 times the tick's real time is the title jumping ahead (MechAssault's skipped intro cinematic: 9 s
 * of game clock in one 0.43 s tick, with the camera cut), so play_stats counts its frame as a loading screen's. A real hitch
 * moves the clock by its real time or less. Marked as a disc load is (play_stats_disc: this frame and the next half second
 * count with the loading screens). Statistics only; --xbox-skip-mark off leaves the frame counted as play. */
static int s_skip_mark = 1;
static void xbp_skip_check(void) /* from xbp_tick_end, before play_stats_shown */
{
    static u32 last_ms;
    static u64 last_us;
    if (!xbp_rate_carry_n || !s_skip_mark) return;
    u32 ms = rate_game_ms(), d = ms - last_ms;
    u64 us = host_ticks(1000000u);
    if (last_us && d >= 1000u && d < 600000u && (u64)d * 1000u >= 4u * (us - last_us)) {
        play_stats_disc(PS_LOADING_BYTES);
        port_log("xbox: tick %u: the game clock moved on %u ms in %llu ms: a skip, counted as a transition\n",
                 xbp_frame_number() + 1u, d, (unsigned long long)((us - last_us) / 1000u));
    }
    last_ms = ms, last_us = us;
}

static void xbp_rate_tick(u32 frame) /* at the tick boundary, from xbp_tick_end */
{
    if (!xbp_rate_hz && s_rate_force < 0) return;
    if (!s_rate_init) s_rate_init = 1, rate_mode(rate_taped());
    if (InterlockedExchange(&s_rate_req, 0)) rate_flip_key();
    for (u32 i = 0; i < s_rate_at_n; i++)
        if (s_rate_at[i] == frame) s_rate_force = !s_rate_on;
    if (!(s_rate_on ? between(frame) : (int)(frame & 1u)))
        for (u32 i = 0; i < xbp_rate_holds_n && i < RATE_HOLDS; i++) s_hold_kept[i] = rd32(xbp_rate_holds[i].a);
    u64 now = xbp_now_ms();
    if (!s_rate_t0) s_rate_t0 = now;
    int want = rate_taped(), flip = want != s_rate_on;
    if (flip) {
        char text[48];
        stretch_end(); /* the stretch that ends: its frame times, in the game log */
        rate_mode(want), s_rate_flips++;
        rate_apply();
        snprintf(text, sizeof text, "%u ticks a second", xbp_sim_hz());
        if (!host_fixed_clock()) host_notice(text);
        game_log_line("rate: %u ticks a second from tick %u", xbp_sim_hz(), frame);
    }
    if (flip || frame % 600u == 0u) /* the flip's own line too, in the run log */
        port_log("xbox: rate %s at tick %u: real %llu ms, game clock %u ms, flips %u, pictures repeated %u (refused %u, cap %u)\n",
                 s_rate_on ? "doubled" : "original", frame, (unsigned long long)(now - s_rate_t0), rate_game_ms(), s_rate_flips,
                 s_repeats, s_repeats_refused, extra_fps());
}

static void xbp_rate_start(void) /* after the options, before the title runs: the title's hooks, and F7 */
{
    if (s_explicit_hz) {
        /* The setting starts doubled too, so that F7's and the menu's recorded picks flip it. A replay of a recording
         * without the setting's note has no picks of it: the run stays at the rate asked. */
        if (!rate_pinned() && xbp_rate_hz) {
            port_options_option("--tick-rate", "double");
            s_rate_force = port_option("tick-rate") == 1 ? -1 : 1;
        }
        rate_mode(!rate_pinned());
    }
    if ((xbp_rate_hz && !rate_pinned()) || s_keys) s_keys = 1, host_console_key = kit_key;
    if (!xbp_rate_hz && s_rate_force < 0) return;
    sixty_install(), carry_install();
    for (u32 i = 0; i < xbp_rate_holds_n && i < RATE_HOLDS && !s_holds_off; i++)
#ifdef XBP_NATIVE_C
        if (xbp_rate_holds[i].fn) /* 0: native C holds it itself */
#endif
        if (!xbp_hook_add(0x484f4c44u, xbp_rate_holds[i].fn, hold_pre, hold_post, NULL, (void *)&xbp_rate_holds[i]))
            port_log("xbox: tick rate: cannot hook %08x (%s)\n", xbp_rate_holds[i].fn, xbp_rate_holds[i].why);
    port_log("xbox: tick rate: %u a second doubled, %u holds%s, F7 %s\n", xbp_room_hz(1), xbp_rate_holds_n, s_holds_off ? " (off)" : "",
             xbp_rate_hz && !rate_pinned() ? "flips it" : "off");
}

/* host_main.cpp refuses these first; a game with its own copy of that file may not. xbp_main.c exits with the same 1. */
static int rate_refuse(const char *value)
{
    char list[32];
    int n = 0;
    for (const u32 *r = xbp_sim_rates(); *r; r++)
        n += snprintf(list + n, sizeof list - n, "%s%u", !n ? "" : r[1] ? ", " : " or ", *r);
    return -port_media_fail(1, "--sim-hz %s: %s takes %s", value, xbp_game_name, list);
}

static int rate_option(const char *arg, const char *value)
{
    if (!strcmp(arg, "--sim-hz")) {
        s_explicit_hz = port_parse_hz(value);
        if (!port_rate_listed(xbp_sim_rates(), s_explicit_hz)) return rate_refuse(value);
        s_rate_force = !rate_pinned();
        return 2;
    }
    if (!strcmp(arg, "--present")) return 2;
    if (!strcmp(arg, "--xbox-rate-toggle")) return 2; /* F7 is on for every title with a tick_rate setting */
    if (!strcmp(arg, "--xbox-rate-holds")) return s_holds_off = !strcmp(value, "off"), 2;
    if (!strcmp(arg, "--xbox-repeat-present")) return s_repeat = !strcmp(value, "on"), 2;
    if (!strcmp(arg, "--xbox-skip-mark")) return s_skip_mark = !strcmp(value, "on"), 2;
    if (strcmp(arg, "--xbox-rate-toggle-at")) return 0;
    for (const char *s = value; *s && s_rate_at_n < 32u; s++) {
        s_rate_at[s_rate_at_n++] = (u32)strtoul(s, (char **)&s, 10);
        if (!*s) break;
    }
    return 2;
}
#endif
