/* The ARM7's translated driver (arm7_native.h): finds the block that starts at the next instruction and runs it and
 * the blocks it chains to, in place of the interpreter (arm7.c's arm7_run). */
#include <string.h>
#include "arm7.h"

/* The host's own bookkeeping, not the guest's: a rewind leaves it, and the next stretch forgets what it knew. */
#pragma data_seg()
#pragma bss_seg()
u32 g_sram_gen[ARM7_PAGES], g_sram_clock = 1u;
static u32 g_began = 1u;          /* the clock when the stretch began */
static u32 g_checked[0x10000];    /* by block (Arm7Native.lookup holds 16 bits): the clock of its last good check, 0 none */

void arm7_native_stretch(void)
{
    if (g_sram_clock > 0xc0000000u) { /* far from wrapping within a stretch */
        memset(g_sram_gen, 0, sizeof g_sram_gen);
        memset(g_checked, 0, sizeof g_checked);
        g_sram_clock = 1u;
    }
    g_began = g_sram_clock;
}

/* b, if the budget starts all its instructions and the RAM still holds the words it was translated from. */
static const Arm7Block *native_ready(const Arm7 *a, const Arm7Block *b)
{
    u32 pc = b->addr, *checked = &g_checked[(u16)(b - a->native->blocks)];
    if (a->cycles <= b->pre_max || pc + 4u * b->nwords > a->ram_size) return NULL;
    if (*checked > g_began) {
        u32 page = (pc & a->ram_mask) >> ARM7_PAGE_SHIFT, last = ((pc & a->ram_mask) + 4u * b->nwords - 1u) >> ARM7_PAGE_SHIFT;
        while (g_sram_gen[page & (ARM7_PAGES - 1u)] < *checked)
            if (page++ == last) return b;
    }
    const u8 *p = a->ram + (pc & a->ram_mask);
    for (u32 k = 0; k < b->nwords; k++, p += 4) {
        u32 w;
        memcpy(&w, p, 4); /* the host is little-endian, as the sound RAM */
        if (w != b->words[k]) return NULL;
    }
    *checked = ++g_sram_clock;
    return b;
}

/* The block of the translated driver that starts at a->next. */
static const Arm7Block *native_block(const Arm7 *a)
{
    const Arm7Native *n = a->native;
    u32 i = (a->next >> 2) - n->first;
    if (i >= n->count || !n->lookup[i]) return NULL;
    return native_ready(a, &n->blocks[n->lookup[i] - 1u]);
}

int arm7_native_run(Arm7 *a)
{
    const Arm7Block *b = native_block(a);
    u64 e0 = a->executed;
    if (!b) return 0;
    while (b) {
        a->native_blocks++;
        u32 nx = b->run(a);
        if (a->fault >= 3 && (a->native_blocks & 4095u) == 0) { /* test only: a wrong block, to show the comparison catches it */
            if (a->fault == 3) a->cycles--;
            else a->r[1] ^= 1u;
        }
        b = nx ? native_ready(a, &a->native->blocks[nx - 1u]) : NULL;
        if (b && a->fast && a->scan_map[(b->addr >> 2) & 255u]) b = NULL; /* a scan loop's head: the fast path first */
    }
    a->native_instr += a->executed - e0;
    return 1;
}
