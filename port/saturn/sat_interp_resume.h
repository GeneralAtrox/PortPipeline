/* Private save-state continuation for sat_interp.c. */
/* ---- save states: the frames open at the safe point, resumed (sat_state.c) */
u32 sat_fn_frame(u32 addr); /* sat_call.c */
static u32 g_resume_odd;
/* frame k ran in the interpreter, or (the interp time model) is an overlay row's: the live build interpreted it */
static int frame_interp(SatCpu *c, int k)
{
    const SatFn *f;
    if (c->ftop[k] & 2u) return 1;
    return !sat_time_calls && k >= 1 && k - 1 < 512 && (f = sat_find_fn(c->stack[k - 1] & 0xdfffffffu)) != NULL && f->ovl;
}
static void resume_stop(u32 pc, u32 op, const char *why)
{
    port_log("state: the resumed frames stopped: %s at %08x (op %04x)\n", why, pc, op);
    sat_where();
    port_exit("a resumed save state met code it cannot run", 1);
}

/* frame k's own sp and entry sp, as run_frame gave the translated function */
static void resume_frame(SatCpu *c, int k)
{
    u32 top = c->ftop[k] & ~3u;
    c->sp = top - sat_fn_frame(k - 1 < 512 ? c->stack[k - 1] : 0u);
    sat_entry_sp = top;
}

enum { RESUME_NATIVE, RESUME_BLOCK, RESUME_OVERLAY };

/* A translated function's call to itself is no tc_call: gen_saturn.py (BODY_SELF) makes it a direct call of its body,
 * in its caller's frame, with r15 and the return address handed over, no stack words read, no call counted or polled
 * and no save point. A resumed frame making that call makes it the same way, so its reads, calls and interrupt polls
 * stay the ones translated code had (Robo Pit, online: 0604b2a8 resumed mid-VS-transition read 8 words more than the
 * other copy, its busy poll took an interrupt one call earlier and the two copies' RAM went apart). r1..r7 stay as the
 * caller held them (translated code reloads only r8..r14 after it); the body reads r0..r3 and T as its frame's call
 * left them (sat_in_r), as it does natively. */
static int resume_self(Ctx *x, int k)
{
    SatCpu *c = sat_cpu_cur();
    const SatFn *f = sat_find_fn(c->stack[k - 1] & 0xdfffffffu);
    u32 entry = sat_entry_sp, r;
    if (!f || !f->fn || f->ovl || f->guard) return 0;
    for (int i = 8; i < 15; i++) c->r[i] = x->R[i];
    sat_entry_sp = x->R[15];
    sat_pr_once(1, x->pr == SENT ? SAT_PR_NONE : x->pr); /* its body's ret_addr: the wrapper's sat_pr_in, in this frame */
    sat_body_in();
    r = sat_body_out(f->fn(x->R[4], x->R[5], x->R[6], x->R[7]));
    sat_pr_once(0, 0u);
    sat_entry_sp = entry;
    c = sat_cpu_cur();
    for (int i = 8; i < 15; i++) x->R[i] = c->r[i];
    x->R[0] = r;
    return 1;
}

/* a call from a resumed frame, made as the frame made it: r4..r7, r0..r3, and with the caller's r15 (its 8 stack words
 * read there) when the function passed it (ftop bit 0 of the frame its calls open; interpreted code always does, as
 * call_out), else from its own sp */
static void resume_call(Ctx *x, u32 target, int k, int mode)
{
    SatCpu *c = sat_cpu_cur();
    TcArgs a;
    u32 r;
    if (mode == RESUME_NATIVE && k >= 1 && (target & 0xdfffffffu) == (c->stack[k - 1] & 0xdfffffffu) && resume_self(x, k))
        return;
    /* Some overlays have a generated function but no block at the
     * call destination. Use its quiet ABI, including uncounted stack
     * reads, just as a generated overlay caller would. */
    int overlay = mode == RESUME_OVERLAY;
    int sp_given = mode != RESUME_NATIVE || !(c->ftop[k + 1] & 1u);
    memset(&a, 0, sizeof a);
    for (int i = 0; i < 4; i++) a.r[i] = x->R[4 + i], a.rlo[i] = x->R[i];
    if (sp_given)
        for (int i = 0; i < 8; i++) a.s[i] = overlay ? sat_peek32(x->R[15] + 4u * (u32)i) : rd32(x->R[15] + 4u * (u32)i);
    for (int i = 1; i < 15; i++) c->r[i] = x->R[i];
    sat_ret = x->pr == SENT ? SAT_PR_NONE : x->pr; /* the return address the SH-2's call hands the callee */
    if (mode != RESUME_NATIVE) c->sp = x->R[15];
    if (overlay) r = sat_ovl_call(target, &a, x->R[15]);
    else if (sp_given) r = tc_call_sp(target, &a, x->R[15]);
    else {
        resume_frame(c, k);
        r = tc_call(target, &a);
    }
    c = sat_cpu_cur();
    for (int i = 1; i < 15; i++) x->R[i] = c->r[i];
    x->R[0] = r;
}

/* After a load the call pending at the safe point has run (r0: its result) and the frames that were open carry on from
 * its return address, here, one flat run over their code. A translated frame's call goes out as the translated function
 * made it (so a translated callee runs native, and the call counts, the interrupt polls and the guest stack are the ones
 * translated code had); its jump stays here, as a translated jump stays in its frame; its return pops the frames up to
 * the one whose return address it took, as the CPU does; only --count-steps translations charge ticks. A frame that
 * ran in the interpreter (ftop bit 1) runs as sat_interp ran it: its steps counted, a call or jump to translated code
 * out through call_out's way, others in place, a return to anything but the sentinel its own, the sentinel its frame's.
 * Ends when the outermost frame returns. A load during the run leaves it (sat_state.c). */
u32 sat_interp_resume(u32 r0, u32 pc, u32 csp)
{
    SatCpu *c = sat_cpu_cur();
    Ctx x;
    int k = c->depth, interp = frame_interp(c, k);
    int counted = SAT_G(counted_frames) && !sat_time_calls;
    memset(&x, 0, sizeof x);
    x.R[0] = r0;
    for (int i = 1; i < 15; i++) x.R[i] = c->r[i];
    resume_frame(c, k);
    x.R[15] = csp ? csp : c->sp; /* the caller's r15 at the pending call: given, or its frame's sp (sat_call_unsafe) */
    x.pr = pc;
    port_log("state: resuming %d frame(s) at %08x\n", k, pc);
    while (k > 0) {
        if (!sat_fallback_ok(pc)) resume_stop(pc, 0, "code outside work RAM");
        if ((sat_interp_depth[(c - g_cpu) & 1] = interp ? (u32)k : 0u) != 0u) sat_cpu_cur()->sp = x.R[15]; /* and the sampler's mark */
        u32 op = fetch(pc), tgt;
        /* An open overlay loop may run for the rest of the session. Use
         * the same guarded blocks as run_context, including re-dispatch
         * after a write to a later instruction. Use a single instruction in a native
         * frame so its translation's accounting applies below. */
        SatBlockFn block = block_at(pc, op);
        x.next = pc + 2u; /* a truncated multi-instruction block leaves next untouched */
        int kd = block ? block(&x, c, interp ? &pc : NULL) : step(&x, op, pc);
        if (kd == K_REDISPATCH) {
            pc = x.next;
            continue;
        }
        if (interp) sat_block_tick();
        else if (counted) tc_steps(1, 0);
        if (block && (kd == K_TRAP || kd == K_FAULT)) op = fetch(pc);
        if (kd == K_TRAP) kd = trap(&x, pc, op) ? K_NONE : K_FAULT;
        if (kd == K_NONE) {
            /* gen_saturn.vblank_waits yields on a taken backwards BT after
             * MOV.B @(flag,GBR),R0 and CMP/PZ R0. Keep the same poll count
             * when a saved translated frame resumes inside that loop. */
            if (!interp && SAT_G(wait_flag) && x.next < pc && (op >> 8) == 0x89u &&
                fetch(pc - 2u) == 0x4011u && fetch(pc - 4u) == (0xc400u | SAT_G(wait_flag))) {
                /* The interrupt calls sat_call without a caller SP. Preserve
                 * the suspended loop's ABI for resume_call after it returns. */
                u32 next_frame = c->ftop[k + 1];
                sat_vblank_wait();
                c->ftop[k + 1] = next_frame;
            }
            pc = x.next;
            continue;
        }
        if (kd == K_FAULT) resume_stop(pc, op, (op >> 8) == 0xc3 ? "trapa" : "an instruction the SH-2 lacks");
        if (kd == K_SLEEP) {
            tc_spin();
            pc += 2u;
            continue;
        }
        if (kd == K_RTE) {
            u32 npc = rd32(x.R[15]), nsr = rd32(x.R[15] + 4u);
            x.R[15] += 8u;
            run_slot(&x, fetch(pc + 2u), pc + 2u);
            set_sr(nsr);
            pc = npc;
            continue;
        }
        tgt = x.tgt;
        if (run_slot(&x, fetch(pc + 2u), pc + 2u) != K_NONE) resume_stop(pc + 2u, fetch(pc + 2u), "a branch in a delay slot");
        if (interp || counted) sat_steps++;
        if (interp && kd != K_RET) { /* sat_interp's way: translated code is called out to, the rest runs in place */
            if (kd == K_CALL && sat_fallback_ok(tgt) && !block_at(tgt, fetch(tgt))) {
                const SatFn *f = sat_find_fn(tgt & 0xdfffffffu);
                if (f && f->ovl && !sat_time_calls && sat_fn_resident(f)) {
                    resume_call(&x, tgt, k, RESUME_OVERLAY);
                    pc += 4u;
                    continue;
                }
            }
            if (translated(tgt)) {
                resume_call(&x, tgt, k, quiet_row(sat_find_fn(tgt & 0xdfffffffu)) ? RESUME_OVERLAY : RESUME_BLOCK);
                if (kd == K_CALL) {
                    pc += 4u;
                    continue;
                }
                tgt = x.pr; /* a jump to translated code returns for this code */
            } else {
                if (!sat_fallback_ok(tgt)) resume_stop(pc, op, "a branch outside work RAM");
                pc = tgt;
                continue;
            }
        } else if (kd == K_CALL) {
            resume_call(&x, tgt, k, RESUME_NATIVE);
            pc += 4u;
            continue;
        } else if (kd == K_JUMP) {
            if (sat_fallback_ok(tgt)) {
                pc = tgt;
                continue;
            }
            resume_call(&x, tgt, k, RESUME_NATIVE); /* a jump to a BIOS service: it runs, then returns for this frame */
            tgt = x.pr;
        }
        int j = k; /* a return: the frames up to the one whose caller's call handed it this address */
        if (tgt == SENT) { /* an interpreted frame returns: its caller carries on where its call handed it */
            tgt = c->site[k];
            x.pr = tgt;
        } else {
            while (j >= 1 && c->site[j] != tgt) j--;
            while (j > 1 && c->site[j - 1] == tgt) j--; /* code jumped to from an open frame returns for the jumper too */
            if (j < 1 && interp) { /* a return inside the interpreted code */
                pc = tgt;
                continue;
            }
            if (j < 1) {
                if (++g_resume_odd <= 8) port_log("state: a resumed frame returned to %08x, no frame's return address: frame %d returns\n", tgt, k);
                j = k;
            }
        }
        if (j >= 2 && (c->ftop[j] & 1u)) x.R[15] = c->ftop[j - 1] & ~3u; /* its caller's r15 was its own entry sp */
        c->last_top = c->ftop[j] & ~3u;
        k = j - 1;
        /* A loader can replace its own callers in RAM. Their saved
         * return sites belong to the old image. Continue in the live
         * outer overlay, with its block timing and the guest's PR. */
        while (k > 1 && sat_fallback_ok(tgt) && block_at(tgt, fetch(tgt))) {
            const SatFn *old = sat_find_fn(c->stack[k - 1] & 0xdfffffffu);
            if (!old || sat_fn_resident(old) || !frame_interp(c, k - 1)) break;
            --k;
        }
        c->depth = k;
        if (k > 0) resume_frame(c, k);
        interp = k > 0 && frame_interp(c, k);
        pc = tgt;
    }
    for (int i = 1; i < 15; i++) c->r[i] = x.R[i];
    return x.R[0];
}

void sat_interp_loaded(void)
{
    g_entry_tail = 0, g_pure = 0;
    g_decline_at[0] = g_decline_at[1] = 0, g_declined[0] = g_declined[1] = 0;
}

void sat_interp_state(SatSt *io) { sat_st(io, &g_vbr, 4), sat_st(io, &sat_steps, sizeof sat_steps); }
