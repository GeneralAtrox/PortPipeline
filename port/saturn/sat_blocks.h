/* Shared register ABI for translated SH-2 blocks and interpreter exits.
 * Nearest existing: sat_cpu.h - SatCpu describes host call frames. A block
 * also needs the live product, PR, branch destination and all sixteen GPRs. */
#ifndef SAT_BLOCKS_H
#define SAT_BLOCKS_H
#include "sat_cpu.h"
#include "sat_wram.h"

typedef struct {
    u32 R[16], pr, mach, macl, next, tgt;
} Ctx;
enum { K_NONE, K_CALL, K_JUMP, K_RET, K_RTE, K_FAULT, K_SLEEP, K_TRAP, K_REDISPATCH };
typedef int (*SatBlockFn)(Ctx *, SatCpu *, u32 *);
typedef struct {
    u32 pc, op;
    SatBlockFn fn;
} SatBlock;

static inline u32 sat_block_word(u32 pc)
{
    const u8 *ram = (pc >> 24 == 6u ? sat_wram_h : sat_wram_l) + (pc & (SAT_WRAM_SIZE - 2u));
    return (u32)ram[0] << 8 | ram[1];
}

static inline u32 sat_block_long(u32 pc)
{
    return sat_block_word(pc) << 16 | sat_block_word(pc + 2u);
}

/* A quantum can end between acknowledging MINIT and loading the command,
 * before the slave has called a handler. Respect the same bounded run as
 * inside a handler. sat_busy_poll yields when inactive or out of budget,
 * and a timer poll still yields directly through sat_poll_hint. */
static inline void sat_block_tick(void)
{
    if ((++sat_steps & (SAT_STEP_Q - 1u)) == 0) {
        if (sat_cpu_id()) sat_busy_poll();
        else tc_spin();
    }
}

/* A null ip means one delay-slot instruction, charged by the caller.
 * Otherwise charge the preceding instruction here, then check the live
 * word AFTER any CPU switch. A changed word needs a fresh lookup and
 * K_REDISPATCH so the dispatcher does not charge the same step twice. */
static inline int sat_block_continue(Ctx *x, SatCpu *c, u32 *ip, u32 pc, u32 expected)
{
    if (!ip) return 0;
    sat_block_tick();
    if (sat_block_word(pc) != expected) {
        x->next = pc;
        return 0;
    }
    *ip = pc;
    c->sp = x->R[15];
    return 1;
}
#endif
