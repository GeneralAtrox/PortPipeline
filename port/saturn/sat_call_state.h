/* Private to sat_call.c. Interrupts, safe points and CPU serialization. */
/* An interrupt handler: runs a translated function on a fresh frame with every register kept, as the CPU's
 * exception entry and rte do. The handler runs with the mask raised to the interrupt's level. */
u32 sat_call_here(u32 addr, u32 level)
{
    SatCpu *c = cur;
    u32 saved_r[16], saved_sr = c->sr, r, keep_ret = sat_ret; /* an interrupt between a call's sat_at and its tc_call */
    g_switches++;
    memcpy(saved_r, c->r, sizeof saved_r);
    c->sr = (c->sr & ~0xf0u) | ((level & 15u) << 4);
    g_irq++;
    r = sat_call((c->sp ? c->sp : 0x060ffc00u) - 64u, addr, 0, 0, 0, 0);
    g_irq--;
    c = cur;
    memcpy(c->r, saved_r, sizeof saved_r);
    c->sr = saved_sr;
    sat_ret = keep_ret;
    return r;
}

void tc_halt(void)
{
    port_log("HALT: the %s SH-2 stopped in an endless loop (tc_halt) after %u vertical blanks\n", sat_cpu_id() ? "slave" : "master",
             sat_vblank_count());
    sat_where();
    port_exit("the game halted", 3);
}

void tc_spin(void)
{
    if (cur == &g_cpu[MASTER]) {
        sat_tt.spin++, sat_tt.spin_fn[0] = sat_tt_fn(0), sat_tt.spin_fn[1] = sat_tt_fn(1);
        sat_cpu_yield();
        sat_spin();
    } else {
        sat_cpu_yield();
    }
}

static int g_vblank_wait = 1; /* game.json "vblank_flags": a loop on a flag the vertical-blank handler sets; --vblank-wait off burns */
void sat_set_vblank_wait(int on) { g_vblank_wait = on; }
void sat_vblank_wait(void) { if (g_vblank_wait) tc_spin(); }

void sat_stub_report(void) { port_log("stubs hit: %d (STUB lines above)\n", g_nstub); }

/* ---- save states (sat_state.c) */
/* Why this call cannot be the safe point (NULL: it can). A load needs only a moment it can leave (the master, no
 * interrupt, no kit hook); a save also needs every open frame to resume: the return address its caller handed it and,
 * for a translated frame whose calls do not give their r15, a frame that pushes nothing (an interpreted frame's stack is
 * the guest's own, ftop bit 1). */
const char *sat_call_unsafe(int saving, u32 site, u32 csp)
{
    SatCpu *c = cur, *s = &g_cpu[SLAVE];
    if (c != &g_cpu[MASTER]) return "the slave SH-2 is running";
    if (g_irq) return "an interrupt handler is running";
#if SAT_CALL_HOOKS
    if (g_hook) return "a kit hook is running (a movie, the logos, a kit menu)";
#endif
    if (check_busy()) return "--fallback check is comparing a call";
    if (!saving) return NULL;
    if (c->tail) return "a jump is waiting";
    if (sat_body_nest) return "a recursive function is inside itself";
    if (c->depth < 1 || c->depth > MAXDEPTH) return "the call chain is empty or too deep";
    if (site == SAT_PR_NONE || !sat_fallback_ok(site)) return "the call has no return address";
    for (int k = 1; k <= c->depth; k++) {
        const SatFn *f = find(c->stack[k - 1] & 0xdfffffffu);
        int sp_given = k == c->depth ? csp != 0 : !(c->ftop[k + 1] & 1u), interp = (c->ftop[k] & 2u) != 0;
        if (k > 1 && (c->site[k] == SAT_PR_NONE || !sat_fallback_ok(c->site[k]))) return "an open frame has no return address";
        if (interp) continue; /* its calls always give r15 (call_out) */
        if (!f) return "an open frame's function has no translation";
        if (!sp_given && f->frame > 64u) { /* the last such frame named (sat_state.c counts by this text's address) */
            /* The same frame can block millions of calls while a menu
             * is open. Format once per function, never per poll. */
            static const SatFn *last;
            static char why[128];
            if (last != f) {
                last = f;
                snprintf(why, sizeof why, "an open frame's stack pointer is not known (%08x, %u bytes)", f->addr, f->frame);
            }
            return why;
        }
    }
    if (s->alive && (g_slave_run || s->tail || (s->depth != 1 && !sat_slave_worker_wait()) ||
                     (s->stack[0] & 0xdfffffffu) != (sat_peek32(0x06000250u) & 0xdfffffffu)))
        return "the slave SH-2 is busy";
    return NULL;
}

u32 sat_fn_frame(u32 addr)
{
    const SatFn *f = find(addr & 0xdfffffffu);
    return f ? f->frame : 0u;
}

/* The SH-2s: the master's registers and open frames (depth first: sat_state.c checks the block's length by it), the
 * slave's registers (on a load it starts again at its entry, so its frames are not kept) and the call bookkeeping. */
void sat_call_state(SatSt *io)
{
    SatCpu *m = &g_cpu[MASTER];
    u32 d = (u32)m->depth;
    sat_st(io, &d, 4);
    if (sat_st_loading(io)) m->depth = (int)d;
    sat_st(io, &sat_entry_sp, 4), sat_st(io, &g_slave_run, 4), sat_st(io, &g_slave_budget, 4);
    for (int i = 0; i < 2; i++) {
        SatCpu *c = &g_cpu[i];
        sat_st(io, c->r, sizeof c->r), sat_st(io, &c->gbr, 4), sat_st(io, &c->sr, 4), sat_st(io, &c->sp, 4);
        sat_st(io, &c->entry_sp, 4), sat_st(io, &c->top, 4), sat_st(io, c->in_r, sizeof c->in_r), sat_st(io, &c->calls, 4);
        sat_st(io, &c->hint, 4), sat_st(io, &c->alive, 4), sat_st(io, &c->last_top, 4);
    }
    for (u32 k = 0; k <= d && k <= MAXDEPTH + 1u; k++) {
        u32 fn = k < 512u ? m->stack[k] : 0u, pop = m->popped[k];
        sat_st(io, &fn, 4), sat_st(io, &m->site[k], 4), sat_st(io, &pop, 4), sat_st(io, m->saved[k], sizeof m->saved[k]);
        sat_st(io, &m->ftop[k], 4);
        if (sat_st_loading(io)) {
            if (k < 512u) m->stack[k] = fn;
            m->popped[k] = (unsigned char)pop;
        }
    }
}

void sat_call_loaded(void)
{
    SatCpu *m = &g_cpu[MASTER], *s = &g_cpu[SLAVE];
    cur = m, sat_interp_depth[0] = sat_interp_depth[1] = 0; /* a load left frames open */
    sat_mem_cpu(MASTER);
    sat_ret = SAT_PR_NONE, g_call_sp = 0, g_ck_open = 0, g_irq = 0;
#if SAT_CALL_HOOKS
    g_hook = 0;
#endif
    m->tail = 0, s->tail = 0, m->ret_next = 0, s->ret_next = 0;
    if (g_dead) {
        DeleteFiber(g_dead);
        g_dead = NULL;
    }
    if (s->fiber) { /* where it was before the load: suspended, never resumed */
        DeleteFiber(s->fiber);
        s->fiber = NULL;
    }
    s->depth = 0;
    if (s->alive) { /* it was idle in its entry's loop (sat_call_unsafe): it starts that entry again, as SSHON leaves it */
        if (!m->fiber) m->fiber = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(NULL);
        g_slave_hint0 = s->hint;
        g_slave_run = 0;
        s->fiber = CreateFiberEx(0, 16u << 20, 0, slave_proc, NULL);
    }
}

/* A rebuilt task enters its translated caller after the completed call.
 * All locals come from guest scalars. run_frame retains tail-call handling. */
u32 sat_task_continue(u32 addr, u32 top, u32 result)
{
    const SatFn *fn = find(addr);
    TcArgs args = {0};
    if (!fn || sat_task_return) port_exit("task: invalid translated continuation", 1);
    for (int i = 0; i < 4; ++i) args.r[i] = cur->r[4+i], args.rlo[i] = cur->r[i];
    sat_task_result = result;
    sat_task_return = 1;
    u32 r = run_frame(fn, top, &args, 0);
    if (sat_task_return) port_exit("task: missing translated continuation", 1);
    return r;
}

/* 1 while a call of fn is open on the master SH-2: a hook can tell which screen of the game is calling */
int sat_call_open(u32 fn)
{
    const SatCpu *c = &g_cpu[MASTER];
    for (int k = 0; k < c->depth && k < 512; k++)
        if ((c->stack[k] & 0xdfffffffu) == fn) return 1;
    return 0;
}
