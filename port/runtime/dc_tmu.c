/* SH-4 TMU channel 1. Time is measured in rewindable DC vertical blanks.
 * P4 retains the values written by the guest. Only the calculated read
 * changes, with a new epoch when the counter or clock source changes. */
#include "platform.h"
#include "dc_rewind_region.h"

#define TSTR  0xffd80004u
#define TCOR1 0xffd80014u
#define TCNT1 0xffd80018u
#define TCR1  0xffd8001cu
#define PPHI 50000000u

static u32 epoch, count;
static int initialized;

u32 dc_tmu_count(u32 initial, u32 reload, u32 control, u32 blanks)
{
    u32 source = control & 7u;
    if (source > 4u) return initial; /* external clock */
    u64 elapsed = (u64)blanks * PPHI / ((u64)PORT_VBLANK_HZ << (2u * (source + 1u)));
    if (elapsed <= initial) return initial - (u32)elapsed;
    return reload - (u32)((elapsed - initial - 1u) % ((u64)reload + 1u));
}

u32 port_tx_tmu1(void)
{
    u32 initial = initialized ? count : *(const volatile u32 *)(uintptr_t)TCNT1;
    if (!(*(const volatile u8 *)(uintptr_t)TSTR & 2u)) return initial;
    return dc_tmu_count(initial, *(const volatile u32 *)(uintptr_t)TCOR1,
                        *(const volatile u16 *)(uintptr_t)TCR1, port_vblank_count() - epoch);
}

/* Called just before a guest control write, while the old clock is live. */
void port_tx_tmu1_before(u32 addr, u32 value)
{
    if (addr == TSTR && !((*(const volatile u8 *)(uintptr_t)TSTR ^ value) & 2u)) return;
    count = addr == TCNT1 ? value : port_tx_tmu1();
    epoch = port_vblank_count();
    initialized = 1;
}
