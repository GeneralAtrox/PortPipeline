/* gba_state.c: save states and their safe points (gba_cpu_bridge.c). */
#ifndef GBA_STATE_H
#define GBA_STATE_H
#include "gba_port.h"

extern unsigned gba_bus_pending, gba_bus_until_event; /* gba_cpu_bridge.c */
/* A safe point: the guest goes on at pc (t: Thumb) with cpu's registers. 1: a state was loaded into cpu, which is
 * halted so that translated calls return to gba_cpu_run. */
int gba_state_poll(gba_cpu_t *cpu, uint32_t pc, uint32_t t, uint32_t *interp_next);
uint32_t gba_swi_resume(const gba_cpu_t *cpu, uint32_t n);
void gba_state_frame(unsigned frame); /* each vertical blank */
void gba_state_register(void);
#endif
