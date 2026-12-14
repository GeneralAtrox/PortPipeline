/* Private to sat_interp.c. A save can interrupt the slave in a
 * MOV.B @Rm,Rn that is waiting on FTCSR.ICF. Restarting the entry
 * clears the first command and charges the prologue a second time. */
#include "sat_slave_state.h"

static Ctx *g_slave_ctx;
static u32 *g_slave_pc;
static SatSlaveWait g_slave_wait;

static void slave_leave(void)
{
    g_slave_ctx = NULL;
    g_slave_pc = NULL;
}

static int waiting(u32 pc, const Ctx *x)
{
    if (!sat_fallback_ok(pc)) return 0;
    u32 op = fetch(pc);
    return (op & 0xf00fu) == 0x6000u && x->R[(op >> 4) & 15] == 0xfffffe11u;
}

/* A translated command worker can be parked one call below the BIOS
 * entry. Only accept the declared timer read, never a nested job. The
 * command cursor is in guest RAM, the other live registers in SatCpu. */
int sat_slave_worker_wait(void)
{
    SatCpu *s = &g_cpu[SLAVE];
    return SAT_G(slave_worker) && s->depth == 2 && s->stack[1] == SAT_G(slave_worker) &&
           (s->ftop[2] & ~3u) && sat_slave_polling() && sat_fallback_ok(SAT_G(slave_poll)) &&
           fetch(SAT_G(slave_poll)) == 0x6010u;
}

int sat_slave_worker_resume(void)
{
    SatCpu *s = &g_cpu[SLAVE];
    if (!SAT_G(slave_worker) || !g_slave_wait.entry || g_slave_wait.pc != SAT_G(slave_poll)) return 0;
    s->depth = 2;
    s->stack[0] = g_slave_wait.entry;
    s->stack[1] = SAT_G(slave_worker);
    s->ftop[2] = g_slave_wait.x.R[15];
    s->ftop[3] = 0;
    s->r[1] = 0xfffffe11u;
    g_slave_wait.entry = 0;
    sat_slave_finish_poll();
    sat_interp_resume(0, SAT_G(slave_poll), s->ftop[2]);
    return 1;
}

int sat_slave_capture(SatSlaveWait *wait)
{
    SatCpu *s = &g_cpu[SLAVE];
    if (!s->alive) return 0;
    /* Another save can arrive before the restored slave's first turn. */
    if (g_slave_wait.entry) {
        *wait = g_slave_wait;
        return 1;
    }
    if (sat_slave_worker_wait()) {
        *wait = (SatSlaveWait){s->stack[0], SAT_G(slave_poll), {0}};
        wait->x.R[1] = 0xfffffe11u;
        wait->x.R[15] = s->ftop[2] & ~3u;
        return 1;
    }
    if (s->depth != 1 || !(s->ftop[1] & 2u)) return 0;
    if (!g_slave_ctx || !sat_slave_polling() || !waiting(*g_slave_pc, g_slave_ctx)) return 0;
    wait->entry = s->stack[0];
    wait->pc = *g_slave_pc;
    wait->x = *g_slave_ctx;
    return 1;
}

void sat_slave_restore(const SatSlaveWait *wait)
{
    slave_leave();
    sat_slave_poll_reset();
    memset(&g_slave_wait, 0, sizeof g_slave_wait);
    if (wait && g_cpu[SLAVE].alive && wait->entry == sat_peek32(0x06000250u) && waiting(wait->pc, &wait->x))
        g_slave_wait = *wait;
}

static void slave_enter(Ctx *x, u32 *pc, u32 entry)
{
    g_slave_ctx = x;
    g_slave_pc = pc;
    if (g_slave_wait.entry == entry && waiting(g_slave_wait.pc, &g_slave_wait.x)) {
        *x = g_slave_wait.x;
        *pc = g_slave_wait.pc;
        sat_slave_finish_poll();
    }
    g_slave_wait.entry = 0;
}
