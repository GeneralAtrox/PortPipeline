/* Private to sat_interp.c: interpreted code's calls and jumps to translated C.
 * Nearest existing: sat_interp.c - these were its functions; it reached its 400-line limit. */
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

/* In the interp time model an overlay row's code is run in place, uncounted: that is the time the live build had for it. Its
 * native C is that code too, so interpreted code calls it, but quietly: the stack words read without the bus and sat_ovl_call,
 * so no call or read is charged. Refused like the other overlay rows, native C whose callers are all interpreted never ran:
 * 0 of Dragon Force's 7; let in as an ordinary call it charged 1 call and 8 reads and moved the clock (2026-12-26). */
static int quiet_row(const SatFn *f) { return f && f->ovl && !sat_time_calls; }

/* a call from interpreted code to translated C (or a BIOS service): r4..r7, the stack words and r0..r3 as TcArgs.
 * Returns 0 when the translation there was declined (not the code in memory): nothing ran, the interpreter runs it */
static int call_out(Ctx *x, u32 target)
{
    SatCpu *c = sat_cpu_cur();
    TcArgs a;
    u32 t = target & 0xdfffffffu;
    if (nores_hit(t)) return 0;
    int quiet = quiet_row(sat_find_fn(t));
    memset(&a, 0, sizeof a);
    for (int i = 0; i < 4; i++) a.r[i] = x->R[4 + i], a.rlo[i] = x->R[i];
    for (int i = 0; i < 8; i++) a.s[i] = quiet ? sat_peek32(x->R[15] + 4u * (u32)i) : rd32(x->R[15] + 4u * (u32)i);
    for (int i = 1; i < 15; i++) c->r[i] = x->R[i];
    c->sp = x->R[15];
    int id = sat_cpu_id() & 1;
    g_decline_at[id] = t, g_decline_depth[id] = c->depth + 1, g_declined[id] = 0;
    sat_ret = x->pr == SENT ? SAT_PR_NONE : x->pr; /* the PR the SH-2 hands the callee (a call: the address after it) */
    int d = c->depth + 1;
    if (d <= MAXDEPTH) c->sp_pop[d] = 0;
    u32 r = quiet ? sat_ovl_call(target, &a, x->R[15]) : tc_call_sp(target, &a, x->R[15]);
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
     * there (its translation counts the same steps when translated code calls it); its native C is called, quietly */
    if (f && (!quiet_row(f) || (f->flags & SAT_FN_NATIVE))) return sat_fn_resident(f); /* an overlay's translation whose code is not in memory now: the interpreter runs what is */
    return sat_bios_native(t & 0xdfffffffu) != 0;
}
