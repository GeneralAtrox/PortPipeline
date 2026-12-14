/* Cooperatively run CE workers on the kit's translated worker stacks.
 * Save the SH-4 and translation state across each host coroutine switch,
 * as the Dreamcast RF scheduler does in tx_jmp.c. A worker yields at a
 * wait, Sleep or ExitThread. The main thread owns the vblank clock. */
#ifndef DC_CE_THREADS_H
#define DC_CE_THREADS_H
#include "sh4_context.h"
#include "perf.h"

#define CE_THREAD_BASE 0x300u
typedef struct {
    HostCoro *coro;
    CeEvent *waiting;
    u64 wake;
    u32 entry, arg, tls, top, result;
    int closed, done;
    s32 priority;
} CeWorker;
static CeWorker workers[GUEST_RF_STACKS], *active;
static HostCoro *ce_main;

static void ce_switch(HostCoro *next)
{
    Sh4Context ctx;
    u32 sp = *port_tx_floor(), top = *port_tx_top(), delta = tx_ovl_delta, depth = g_perf_depth;
    int whole = port_tx_fpu_whole(0);
    sh4_context_save(&ctx);
    host_coro_switch(next);
    sh4_context_load(&ctx);
    *port_tx_floor() = sp;
    *port_tx_top() = top;
    tx_ovl_delta = delta;
    g_perf_depth = depth;
    port_tx_fpu_whole(whole);
}

static void worker_exit(u32 code)
{
    active->result = code;
    active->done = 1;
    ce_switch(ce_main);
    port_exit("resumed completed CE worker", PORT_EXIT_FAILED);
}

static void worker_start(void *arg)
{
    CeWorker *w = arg;
    *port_tx_floor() = *port_tx_top() = w->top;
    g_perf_depth = tx_ovl_delta = 0;
    sh4_ldc_gbr(w->tls);
    PortTcArgs cb = {0};
    cb.r[0] = w->arg;
    port_log("Windows CE: started thread %08x on stack %08x\n", w->entry, w->top);
    worker_exit(tc_call(w->entry, &cb));
}

static void advance_workers(void *arg)
{
    (void)arg;
    if (active) return;
    u64 now = dc_game_ticks(1000);
    for (u32 i = 0; i < _countof(workers); i++) {
        CeWorker *w = &workers[i];
        if (!w->coro || w->done || (now < w->wake && !(w->waiting && w->waiting->signalled))) continue;
        active = w;
        ce_switch(w->coro);
        active = NULL;
    }
}

static void wait_event(CeEvent *event, u32 ms)
{
    u64 wake = ms == INFINITE ? UINT64_MAX : dc_game_ticks(1000) + ms;
    if (active) {
        active->wake = wake;
        active->waiting = event;
        ce_switch(ce_main);
        active->waiting = NULL;
    } else {
        advance_workers(NULL);
        while ((!event || !event->signalled) && dc_game_ticks(1000) < wake) port_wait_vblank();
    }
}

static u32 thread_call(const CeImport *imp, const PortTcArgs *args)
{
    const u32 *r = args->r;
    const char *name = imp->name;
    if (!strcmp(name, "ord_492")) { /* CreateThread */
        u32 entry = r[2] | GUEST_RAM_BASE;
        if (active || r[0] || r[1] > GUEST_RF_STACK_SIZE || args->s[4] || !port_code_function(entry))
            return unsupported(imp, args);
        if (!ce_main) {
            ce_main = host_coro_self();
            if (!ce_main) return 0;
            port_add_vblank_task(advance_workers, NULL);
        }
        for (u32 i = 0; i < _countof(workers); i++) {
            CeWorker *w = &workers[i];
            if (w->coro && !(w->done && w->closed)) continue;
            if (w->coro) host_coro_delete(w->coro);
            u32 tls = w->tls ? w->tls : local_resize(0, 4096, 0);
            memset(w, 0, sizeof *w);
            w->top = guest_rf_stack_top(i);
            if (!tls || !w->top) return 0;
            w->tls = tls;
            memset(ce_span(tls, 4096), 0, 4096);
            w->entry = entry;
            w->arg = r[3];
            w->coro = host_coro_create(worker_start, w);
            if (!w->coro) return 0;
            if (args->s[5]) *(u32 *)ce_span(args->s[5], 4) = CE_THREAD_BASE + i;
            advance_workers(NULL);
            return CE_THREAD_BASE + i;
        }
        return 0;
    }
    if (!strcmp(name, "ord_496")) {
        wait_event(NULL, r[0]);
        return 0;
    }
    if (!strcmp(name, "ord_6")) {
        if (active) worker_exit(r[0]);
        return unsupported(imp, args);
    }
    CeWorker *w = &workers[r[0] - CE_THREAD_BASE];
    if (!w->coro || w->closed) return FALSE;
    if (!strcmp(name, "ord_553")) w->closed = 1;
    else if (!strcmp(name, "ord_518")) *(u32 *)ce_span(r[1], 4) = w->done ? w->result : STILL_ACTIVE;
    else if (!strcmp(name, "ord_514")) w->priority = (s32)r[1];
    else return unsupported(imp, args);
    return TRUE;
}
#endif
