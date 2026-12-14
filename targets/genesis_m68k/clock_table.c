/* Nearest existing: m68k_cycles.h. Materialize static deltas from that
   same source for the Python block planner using the build compiler. */
#include <stdio.h>
#define GEN_CLOCK_TABLE
#include "m68k_cycles.h"

int main(void)
{
    FILE *out = fopen("clock_table.bin", "wb");
    if (!out) return 1;
    for (unsigned op=0; op<65536; ++op) {
        int cost = m68k_extra_clocks(op);
        if (fwrite(&cost, sizeof cost, 1, out) != 1) return 1;
    }
    return fclose(out) != 0;
}
