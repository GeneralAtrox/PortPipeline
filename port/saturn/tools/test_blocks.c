/* Quantum boundaries inside straight-line SH-2 code.
 * Nearest existing: test_trapa.c checks interpreter frames, not block continuation. */
#include <assert.h>
#include <stdio.h>
#include "sat_blocks.h"

unsigned long long sat_steps;
int sat_ist_n[2], sat_ist_base[2];
static int slave, spins, polls, replace;
static u8 code[4] = {0, 9, 0, 9};

u8 *sat_ram_l(void) { return code; }
u8 *sat_ram_h(void) { assert(0); return NULL; }
int sat_cpu_id(void) { return slave; }
void tc_spin(void)
{
    spins++;
    if (replace) code[3] = 11;
}
void sat_busy_poll(void) { polls++; }

int main(void)
{
    const u32 pc = SAT_WRAM_L_BASE + 2u;
    u32 ip = pc - 2u;
    SatCpu cpu = {0};
    Ctx x = {0};
    x.R[15] = pc + 64u;
    sat_steps = SAT_STEP_Q - 1u;
    assert(!sat_block_continue(&x, &cpu, NULL, pc, 9));
    assert(!spins && sat_steps == SAT_STEP_Q - 1u);
    assert(sat_block_continue(&x, &cpu, &ip, pc, 9));
    assert(spins == 1 && sat_steps == SAT_STEP_Q && ip == pc && cpu.sp == x.R[15]);

    slave = 1;
    /* The outer dispatcher has acknowledged the command but has yet to
     * load its pointer. An unconditional turn would let the master replace it. */
    sat_ist_n[SLAVE] = sat_ist_base[SLAVE] = 7;
    replace = 1;
    sat_steps = SAT_STEP_Q - 1u;
    assert(sat_block_continue(&x, &cpu, &ip, pc, 9));
    assert(spins == 1 && polls == 1);
    sat_ist_n[SLAVE]++;
    sat_steps = SAT_STEP_Q - 1u;
    assert(sat_block_continue(&x, &cpu, &ip, pc, 9));
    assert(spins == 1 && polls == 2);

    /* The other CPU changed the very next word during the turn. */
    slave = 0;
    ip = pc - 2u;
    sat_steps = SAT_STEP_Q - 1u;
    assert(!sat_block_continue(&x, &cpu, &ip, pc, 9));
    assert(spins == 2 && x.next == pc && ip == pc - 2u && sat_steps == SAT_STEP_Q);
    assert(sat_block_word(x.next) == 11);
    puts("PASS block continuation, delay slot, slave budget and code change during spin");
    return 0;
}
