/* Private to sat_call.c: calls and jumps from an overlay row (sat.h sat_ovl_call).
 * Nearest existing: sat_call.c - these stand on its call_in; it reached its 400-line limit. */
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
    sat_window_read(b, sp);
}

static u32 ovl_call_in(u32 target, const TcArgs *a, u32 sp, const SatFn *bound)
{
    TcArgs b;
    u32 win = window_take();
    if (sat_time_calls || live_translated(target & 0xdfffffffu, bound)) {
        if (win && win == sp && sat_read_counts(8)) sat_window_sp = win; /* the 8 reads counted, the words left in place */
        else stack_reads(&b, a, sp ? sp : sat_entry_sp), a = &b; /* sp 0: a caller that never moved r15 (the kit places the frame) */
        g_call_sp = sp;
        return call_in(target, a, 0, bound);
    }
    sat_window_sp = win;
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
