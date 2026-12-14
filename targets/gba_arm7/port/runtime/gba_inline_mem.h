/* Optional translated bus fast paths. The bridge handles every access that
   can advance devices, raise an IRQ, wait, or observe a cartridge device. */
#ifndef GBA_INLINE_MEM_H
#define GBA_INLINE_MEM_H
#include "gba_port.h"

extern unsigned gba_bus_pending, gba_bus_until_event;

static inline const uint8_t *gba_fast_read_ptr(uint32_t a, unsigned width)
{
    if (a >> 24 == 2)
        return gba_machine.ewram + (a & 0x3ffffu);
    /* Page 0D can be EEPROM. The GPIO exclusion covers both halves of a word. */
    if (a >= 0x08000000u && a < 0x0d000000u &&
        !(a >= 0x080000c4u && a < 0x080000ccu)) {
        size_t off = a & 0x1ffffffu;
        if (off < gba_machine.rom_size && width <= gba_machine.rom_size - off)
            return gba_machine.rom + off;
    }
    return NULL;
}

static inline int gba_fast_bus_ready(void)
{
    if (gba_bus_pending + 1u >= gba_bus_until_event)
        return 0;
    ++gba_bus_pending;
    return 1;
}

static inline uint32_t gba_fast_r8(gba_cpu_t *cpu, uint32_t a)
{
    const uint8_t *p = gba_fast_read_ptr(a, 1);
    return p && gba_fast_bus_ready() ? *p : gba_r8(cpu, a);
}

static inline uint32_t gba_fast_r16(gba_cpu_t *cpu, uint32_t a)
{
    const uint8_t *p = gba_fast_read_ptr(a & ~1u, 2);
    if (!p || !gba_fast_bus_ready()) return gba_r16(cpu, a);
    uint32_t v = gba_le16(p);
    gba_machine.bus = v * 0x10001u;
    return v;
}

static inline uint32_t gba_fast_r32(gba_cpu_t *cpu, uint32_t a)
{
    const uint8_t *p = gba_fast_read_ptr(a & ~3u, 4);
    if (!p || !gba_fast_bus_ready()) return gba_r32(cpu, a);
    return gba_machine.bus = gba_le32(p);
}

static inline uint32_t gba_fast_ld32(gba_cpu_t *cpu, uint32_t a)
{
    return gba_ror(gba_fast_r32(cpu, a & ~3u), (a & 3u) * 8u);
}

static inline uint32_t gba_fast_ld16(gba_cpu_t *cpu, uint32_t a)
{
    return gba_ror(gba_fast_r16(cpu, a & ~1u), (a & 1u) * 8u);
}

static inline uint32_t gba_fast_ld8s(gba_cpu_t *cpu, uint32_t a)
{
    return (uint32_t)(int32_t)(int8_t)(uint8_t)gba_fast_r8(cpu, a);
}

static inline uint32_t gba_fast_ld16s(gba_cpu_t *cpu, uint32_t a)
{
    if (a & 1u) return gba_fast_ld8s(cpu, a);
    return (uint32_t)(int32_t)(int16_t)(uint16_t)gba_fast_r16(cpu, a);
}

static inline int gba_fast_can_write(uint32_t a)
{
    return a >> 24 == 2 && !gba_machine.halted && !gba_machine.wait_mask && gba_fast_bus_ready();
}

static inline void gba_fast_w8(gba_cpu_t *cpu, uint32_t a, uint32_t v)
{
    if (gba_fast_can_write(a)) gba_machine.ewram[a & 0x3ffffu] = (uint8_t)v;
    else gba_w8(cpu, a, v);
}

static inline void gba_fast_w16(gba_cpu_t *cpu, uint32_t a, uint32_t v)
{
    if (gba_fast_can_write(a)) gba_put16(gba_machine.ewram + (a & 0x3fffeu), v);
    else gba_w16(cpu, a, v);
}

static inline void gba_fast_w32(gba_cpu_t *cpu, uint32_t a, uint32_t v)
{
    if (gba_fast_can_write(a)) gba_put32(gba_machine.ewram + (a & 0x3fffcu), v);
    else gba_w32(cpu, a, v);
}
#endif
