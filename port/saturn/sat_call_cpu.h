/* Private to sat_call.c. Function lookup, diagnostics and CPU scheduling. */
int sat_fn_resident(const SatFn *f)
{
    return (!f->sig || sat_sig_ok(f->sig)) && (!f->guard || sat_resident(f->addr, f->guard[0], f->guard[1], f->guard[2], f->guard[3]));
}

/* The table is sorted by address. Overlays that load at the same place (Dragon Force's DF.BIN and FIELD0..7.BIN over /0
 * at 06010000) each have their own translation of an address (gen_saturn.py --overlay): the one whose guard words are in
 * memory now runs; with none of them there, the first, whose guard then hands the call to sat_absent. */
/* --interp-range LO-HI[,LO-HI...] (hex, HI excluded; a bisecting aid, with --fallback on): the translated functions whose
 * address is in a range are treated as untranslated, so the SH-2 interpreter runs them as it runs code with no translation.
 * Halving the ranges finds the translation behind a fault the interpreter does not have. */
static u32 g_ir[16][2], g_oir[16][2];
static int g_nir, g_noir;
static int parse_ranges(const char *v, u32 r[16][2])
{
    int n = 0;
    while (v && *v && n < 16) {
        char *e;
        u32 lo = (u32)strtoul(v, &e, 16), hi;
        if (*e != '-') break;
        hi = (u32)strtoul(e + 1, &e, 16);
        r[n][0] = lo, r[n][1] = hi, n++;
        v = *e == ',' ? e + 1 : e;
    }
    return n;
}
void sat_interp_range_option(const char *v) { g_nir = parse_ranges(v, g_ir); }
/* --ovl-interp LO-HI[,LO-HI...]: the overlay rows (SatFn.ovl) in a range are left out, as the build without translated
 * overlays had them (its interpreter ran that code); the image's rows stay. 0-ffffffff is the live build's table: the same
 * exe then runs as it, the answer key for the overlays' translation, and halving the ranges finds a function that differs. */
void sat_ovl_interp_option(const char *v) { g_noir = parse_ranges(v, g_oir); }
static int ovl_out(const SatFn *f)
{
    for (int i = 0; f->ovl && i < g_noir; i++)
        if (f->addr - g_oir[i][0] < g_oir[i][1] - g_oir[i][0]) return 1;
    return 0;
}

static const SatFn *find(u32 addr)
{
    int lo = 0, hi = sat_nfns;
    for (int i = 0; i < g_nir; i++)
        if (addr - g_ir[i][0] < g_ir[i][1] - g_ir[i][0]) return NULL;
    while (lo < hi) {
        int mid = (lo + hi) >> 1;
        if (sat_fns[mid].addr < addr) lo = mid + 1;
        else hi = mid;
    }
    if (lo >= sat_nfns || sat_fns[lo].addr != addr) return NULL;
    int first = -1, n = 0;
    for (int i = lo; i < sat_nfns && sat_fns[i].addr == addr; i++)
        if (!ovl_out(&sat_fns[i])) n++, first = first < 0 ? i : first;
    if (first < 0) return NULL;
    if (n > 1)
        for (int i = lo; i < sat_nfns && sat_fns[i].addr == addr; i++)
            if (!ovl_out(&sat_fns[i]) && sat_fn_resident(&sat_fns[i])) return &sat_fns[i];
    return &sat_fns[first];
}

/* --time-trace on: a line per vertical blank with what drives the fixed clock's blanks (sat_sys.c sat_irq_poll: a spin is
 * a blank at once; the call count's, bus reads' and wait hints' polls count towards one), so two runs can be lined up and
 * the first blank whose time differs found */
static int g_tt;
static u32 g_tt_spin, g_tt_callpoll, g_tt_hint, g_tt_busy, g_tt_calls_vb;
/* "on", or "calls:VB": also a line per counted call (its target and return address) in blank VB */
void sat_time_trace_option(const char *v)
{
    g_tt = v && (!strcmp(v, "on") || !strncmp(v, "calls:", 6));
    g_tt_calls_vb = v && !strncmp(v, "calls:", 6) ? (u32)strtoul(v + 6, NULL, 10) : 0u;
}
void sat_time_trace_vb(void)
{
    if (g_tt)
        port_log("time vb %u steps %llu calls %u %u reads %u spins %u callpolls %u hints %u busy %u\n", sat_vblank_count(),
                 (unsigned long long)sat_steps, g_cpu[MASTER].calls, g_cpu[SLAVE].calls, sat_mem_reads(), g_tt_spin, g_tt_callpoll,
                 g_tt_hint, g_tt_busy);
}

SatCpu *sat_cpu_cur(void) { return cur; }
const SatFn *sat_find_fn(u32 addr) { return find(addr); }

static void stub_why(u32 addr, const char *why)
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
}

static void stub_named(u32 addr) { stub_why(addr, "no translated function"); }

/* The guard gen_saturn.py --guard puts at the start of a translation of code the game loads at run time (Dragon Force's
 * /0 carries code that runs at 00210000 in work RAM low; DF.BIN and FIELD0..7.BIN load over /0 at 06010000): the translation is
 * that code only while the 16 bytes at its start are the ones it was made from. Another overlay's code there is never run
 * as this one's: it is a STUB until a translation of it (or an interpreter) is there. */
int sat_resident(u32 addr, u32 w0, u32 w1, u32 w2, u32 w3)
{
    u32 a = addr & ~3u;
    if (sat_peek32(a) == w0 && sat_peek32(a + 4u) == w1 && sat_peek32(a + 8u) == w2 && sat_peek32(a + 12u) == w3) {
        sat_interp_resident_seen();
        return 1;
    }
    return 0;
}

/* Files loaded at one address can start a function with the same 16 bytes and differ after them (Dragon Force's FIELD0..7.BIN
 * at 06010000 share their first 0x64 bytes): such a translation also checks words of its own file the others hold otherwise. */
int sat_sig_ok(const u32 *sig)
{
    for (u32 i = 0; i < sig[0]; i++)
        if (sat_peek32(sig[1 + 2 * i]) != sig[2 + 2 * i]) return 0;
    return 1;
}

u32 sat_absent(u32 addr)
{
    if (sat_interp_declines(addr)) return 0; /* the interpreter branched here: it runs the code that is there itself */
    if (sat_fallback_on && sat_fallback_ok(addr)) { /* the interpreter runs the code that is there, in this frame (sat_interp.c) */
        TcArgs a;
        memset(&a, 0, sizeof a);
        for (int i = 0; i < 4; i++) a.r[i] = cur->r[4 + i], a.rlo[i] = cur->in_r[i];
        return sat_interp_marked((u32)(cur - g_cpu), cur->depth, addr, sat_entry_sp, &a, 0); /* the rest of this frame */
    }
    stub_why(addr, "no matching translation (the code there is not the code translated)");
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
            g_tt_hint++;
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
        g_tt_busy++;
        sat_perf_poll();
        sat_wait_poll();
    }
    sat_cpu_yield();
}

static VOID CALLBACK slave_proc(PVOID unused)
{
    (void)unused;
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
