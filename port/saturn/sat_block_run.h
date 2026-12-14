/* Private dispatch for sat_interp.c. A conventional build has no block
 * table. Pure checks must always run through the independent decoder. */
#if defined(__has_include)
#if __has_include("sat_blocks_gen.h")
#include "sat_blocks_gen.h"
#define SAT_HAS_BLOCKS 1
#endif
#endif

static SatBlockFn block_at(u32 pc, u32 op)
{
#ifdef SAT_HAS_BLOCKS
    if (!g_pure) return sat_lookup(pc, op);
#else
    (void)pc;
    (void)op;
#endif
    return NULL;
}

static int run_slot(Ctx *x, u32 op, u32 pc)
{
    SatBlockFn fn = block_at(pc, op);
    /* A null continuation limits the body to exactly one instruction. */
    return fn ? fn(x, sat_cpu_cur(), NULL) : step(x, op, pc);
}
