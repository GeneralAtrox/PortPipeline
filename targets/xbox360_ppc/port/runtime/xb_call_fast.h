/* xb_call.c, how translated code enters a call (one translation unit with it).
 *
 * XB_CALL_FAST (on unless =0): with no per-call diagnostic asked for (XB_TRACE, XB_FAULT, XB_ARGLOG, XB_TRACE_DUMP; XB_PADLOG is tested at
 * each call) a call goes straight to tc_call_inner. That is the same lookup, frame, profiling, suspension, script flow and unwinding, without
 * call_traced's tests and its 256-byte dump buffer, which cost every call a stack check */
static int s_call_fast = -1;

static __declspec(noinline) void call_fast_decide(void)
{
    const char *e = getenv("XB_CALL_FAST");
    if (!s_watch_init) watch_init();
    if (s_fault_n < 0) fault_setup();
    LONG on = !(e && e[0] == '0') && !s_watch_n && !s_fault_n && !getenv("XB_ARGLOG") && !getenv("XB_TRACE_DUMP");
    if (InterlockedCompareExchange((volatile LONG *)&s_call_fast, on, -1) == -1)
        port_log("calls: the fast path (XB_CALL_FAST) %s\n", on ? "on" : "off");
}

static __forceinline u64 call_any(u32 target, const TcArgs *args, const XbFn *known)
{
    if (s_call_fast < 0) call_fast_decide();
    if (!s_call_fast || xb_padlog > 0) return call_traced(target, args, known);
#ifdef XB_FLOW_CALLS
    if (target >= XB_FLOW_LO && target <= XB_FLOW_HI) xb_flow_call(target, args);
#endif
    return tc_call_inner(target, args, 0, known);
}

u64 tc_call(u32 target, const TcArgs *args)
{
    return call_any(target, args, NULL);
}

/* Build time resolves the slot, so calling through it still honours a replaced
 * thunk and takes the same trace, profiling, suspension and unwinding path. */
u64 xb_tc_call_slot(unsigned slot, const TcArgs *args)
{
    const XbFn *fn = &xb_fn_table[slot];
    return call_any(fn->addr, args, fn);
}

f64 xb_tc_callf_slot(unsigned slot, const TcArgs *args)
{
    (void)xb_tc_call_slot(slot, args);
    return xb_last_f;
}

/* A call the nativiser's vector_carry pass found cannot reach a vector register: the caller keeps its own copies. XB_VMX_CHECK=1 compares
 * the thread's vector file across it (counted with the vector helpers, as "carry") */
u64 xb_tc_call_slot_nv(unsigned slot, const TcArgs *args)
{
    if (xb_vmx_mode != 2) return xb_tc_call_slot(slot, args);
    u32 before[128][4], bad[4] = {0}, none[4] = {0};
    memcpy(before, tc_vr, sizeof before);
    u64 r = xb_tc_call_slot(slot, args);
    bad[0] = memcmp(before, tc_vr, sizeof before) != 0;
    xb_vmx_check(112, "carry", bad, none);
    return r;
}

f64 xb_tc_callf_slot_nv(unsigned slot, const TcArgs *args)
{
    (void)xb_tc_call_slot_nv(slot, args);
    return xb_last_f;
}

f64 tc_callf(u32 target, const TcArgs *args)
{
    (void)tc_call(target, args);
    return xb_last_f;
}
/* First touch stays on the regular route, as do diagnostic and observable
 * call edges. The translated leaf has no nonlocal exit or guest children. */
int xb_leaf_ready(unsigned slot, XbThunk expected)
{
#ifdef PORT_LUA_MODS
    (void)slot; (void)expected;
    return 0;
#else
    if (s_call_fast != 1 || xb_padlog > 0 || g_perf_live || qa_watching ||
        xb_suspends || xb_vmx_mode == 2 || !s_listed || !s_touched || !s_touched[slot]) return 0;
    /* Startup diagnostics and table-only redirects can replace a thunk
     * without removing the translated source from the build. */
    if (xb_fn_table[slot].fn != expected) return 0;
    u32 target = xb_fn_table[slot].addr;
#ifdef XB_FLOW_CALLS
    if (target >= XB_FLOW_LO && target <= XB_FLOW_HI) return 0;
#endif
#ifdef XB_XMA_SUBMIT
    if (target == XB_XMA_SUBMIT) return 0;
#ifdef XB_XMA_SUBMIT_FMOD
    if (target == XB_XMA_SUBMIT_FMOD) return 0;
#endif
#endif
    static const u64 empty_nv[18] = {0};
    tc_nv = empty_nv;
    s_trace[s_trace_n++ & 31] = target;
    return 1;
#endif
}
