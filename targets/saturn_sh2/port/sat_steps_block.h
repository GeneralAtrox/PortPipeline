/* A straight run of overlay code with its time counted once. tools/nativise_steps.py writes each run twice:
 *
 *   if (sat_steps_room(K)) { the statements, each access straight into work RAM; else give back the steps not yet run and
 *                            go to the same statement in the other copy }
 *   else                   { the statements and their tc_steps points as translated, over the bus }
 *
 * The other CPU, an interrupt and a device can look at sat_steps only from inside a bus access or a quantum's end. The
 * first copy makes neither: the run ends inside the quantum, and an access that is not plain work RAM, or is the read
 * that polls (sat_read_counts), leaves it before it is made, with the count put right.
 * Nearest existing: sat_inline_mem.h - the accesses themselves, whose tests this shares; it leaves the time points be. */
#ifndef SAT_STEPS_BLOCK_H
#define SAT_STEPS_BLOCK_H

#include "sat_inline_mem.h"

/* K steps counted, or 0: a quantum ends in them, or --time-model calls counts none */
static __forceinline int sat_steps_room(u32 k)
{
    if (sat_time_calls || ((u32)sat_steps & (SAT_STEP_Q - 1u)) + k >= SAT_STEP_Q) return 0;
    sat_steps += k;
    return 1;
}

#define SAT_BLOCK_LEAVE(left, at) do { sat_steps -= (left); goto at; } while (0)
#define SAT_BLOCK_8(p) (*(p))
#define SAT_BLOCK_16(p) _byteswap_ushort(*(const u16 *)(p))
#define SAT_BLOCK_32(p) _byteswap_ulong(*(const u32 *)(p))
#define SAT_BLOCK_PUT8(p, v) (*(p) = (v))
#define SAT_BLOCK_PUT16(p, v) (*(u16 *)(p) = _byteswap_ushort(v))
#define SAT_BLOCK_PUT32(p, v) (*(u32 *)(p) = _byteswap_ulong(v))

/* the bus, by names the inline_mem pass leaves alone: the second copy is for the accesses that need it */
#define sat_bus_rd8 rd8
#define sat_bus_rd16 rd16
#define sat_bus_rd32 rd32
#define sat_bus_sx8 sx8
#define sat_bus_sx16 sx16
#define sat_bus_wr8 wr8
#define sat_bus_wr16 wr16
#define sat_bus_wr32 wr32

#endif
