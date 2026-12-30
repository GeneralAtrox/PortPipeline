/* Nearest existing: bus.h. Side-effect-free inline access to complete
   ROM/RAM spans. The first cold access publishes the exact bus offset,
   subsequent accesses pay only the difference, preserving all waits. */
#pragma once
#include "gen_cpu.h"
extern u8 rom[], ram[], visited[];
extern u32 gen_event_cyc, gen_fast_rom_end, native, steps;
extern unsigned sampled_hint;
void gen_record(u32 pc);
int gen_native_call(u32 index); /* native_c.h: 0 to interpret the original this once */
void gen_observer(u32 pc); /* a native C package's, only where it lists observed instructions */
u32 gen_poll_distance(u32 address, u32 width, u32 read_cycle);

#ifdef GEN_CAUSAL
void probe_visit(u32 pc);
#endif
static inline void gen_visit(u32 pc)
{
#ifdef GEN_CAUSAL
    probe_visit(pc);
#endif
#ifndef PLAY
    if (!visited[pc/2]) gen_record(pc);
#else
    (void)pc;
#endif
}

static inline int gen_ram_span(u32 a, u32 bytes)
{
    a &= 0xffffff;
    return a >= 0xe00000 && bytes <= 0x1000000-a;
}

static inline int gen_read_span(u32 a, u32 bytes)
{
    a &= 0xffffff;
    return gen_ram_span(a, bytes) || (a < gen_fast_rom_end && bytes <= gen_fast_rom_end-a);
}

static inline u32 gen_load(u32 a, int size)
{
    a &= 0xffffff;
    u32 v = 0;
    for (int i=0; i<size; i++, a++)
        v = v<<8 | (a >= 0xe00000 ? ram[a & 65535] : rom[a]);
    return v;
}

static inline void gen_store(u32 a, int size, u32 value)
{
    while (size) {
        ram[(a + --size) & 65535] = (u8)value;
        value >>= 8;
    }
}

static inline u32 gen_rd(u32 a, int size, u32 pc)
{
    m68k.pc = pc;
    return m_rd(a, size);
}

static inline void gen_wr(u32 a, int size, u32 value)
{
    m_wr(a, size, value);
}

static inline u32 gen_read(u32 a, int size, u32 pc, u32 offset, u32 *paid)
{
    if (gen_read_span(a, size)) return gen_load(a, size);
    m68k.cyc += offset - *paid;
    *paid = offset;
    m68k.pc = pc;
    return sat_snd_rd(a, size);
}

static inline void gen_write(u32 a, int size, u32 value, u32 offset, u32 *paid)
{
    if (gen_ram_span(a, size)) gen_store(a, size, value);
    else {
        m68k.cyc += offset - *paid;
        *paid = offset;
        sat_snd_wr(a, size, value);
    }
}
