/* The fixture package's native C (test_native_c.py assembles the cartridge these addresses are in). */
#include "gen_native.h"

int fixture_inits, fixture_resets, fixture_pc_at_init; /* host_fixture.c prints them */
void fixture_init(void) { ++fixture_inits; fixture_pc_at_init = (int)m68k.pc; }
void fixture_reset(void) { ++fixture_resets; }

static void flags(u32 v, int size)
{
    u32 top = size == 2 ? 0x8000u : 0x80000000u;
    m68k.sr = (u16)((m68k.sr & ~15u) | (v & top ? 8u : 0u) | (v ? 0u : 4u));
}

/* 32 words summed and stepped, always the same clocks */
void sum_words(void)
{
    u32 a = m68k.a[1] = 0xff1000, sum = 0, carry = 0;
    for (int i = 0; i < 32; ++i, a += 2) {
        u32 v = gen_load(a, 2);
        sum = (sum + v) & 65535;
        gen_store(a, 2, v + 1);
        carry = v == 0xffff;
    }
    m68k.a[1] = a;
    m68k.d[0] = sum;
    m68k.d[1] = 0xffff;
    m68k.sr = (u16)((m68k.sr & ~16u) | (carry ? 16u : 0u));
    gen_store(0xff0010, 2, sum);
    flags(sum, 2);
}

/* Fills d3+1 words. Its first instruction is its loop, and the data sets its clocks. */
void fill_words(void)
{
    u32 n = (m68k.d[3] & 65535) + 1;
    for (u32 i = 0; i < n; ++i, m68k.a[2] += 2) gen_store(m68k.a[2], 2, m68k.d[2]);
    m68k.d[3] = (m68k.d[3] & 0xffff0000u) | 0xffff;
    flags(m68k.d[2] & 65535, 2);
    gen_native_charge(n*8 + (n-1)*10 + 14 + 16 + FIXTURE_EXTRA);
}
