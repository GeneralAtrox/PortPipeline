#include "gba_inline_mem.h"
#include "base.h"
#include "gba_interp.h"
#include "gba_state.h"
#include "save_state.h"

#include <stdlib.h>
#include <string.h>

enum { IRQ_RETURN = 0x00000100 };
static unsigned s_inside_irq;
unsigned gba_bus_pending, gba_bus_until_event;
static uint32_t s_interp_next = 1; /* where the last interpreted step went */

static void irq_poll(gba_cpu_t *cpu)
{
    Gba *g = &gba_machine;
    uint32_t handler;
    gba_cpu_t saved;
    if (s_inside_irq || (cpu->ctl & 0x80) || !gba_irq_pending(g)) return;
    handler = gba_le32(g->iwram + 0x7ffc);
    if (!handler) return;
    saved = *cpu;
    s_inside_irq = 1;
    cpu->ctl = (cpu->ctl & 0x40) | 0x92;
    cpu->spsr = gba_cpsr(&saved);
    cpu->r[0] = 0x04000000;
    cpu->r[13] = 0x03007fa0;
    cpu->r[14] = IRQ_RETURN;
    gba_jump(cpu, handler, handler & 1);
    gba_run_until(cpu, IRQ_RETURN);
    if (gba_bus_pending) gba_cpu_tick(cpu, 0);
    s_inside_irq = 0;
    if (!cpu->halted) *cpu = saved;

    /* A handler can return with an IRQ still asserted. */
    if (gba_irq_pending(g)) gba_bus_until_event = 1;
}

void gba_cpu_tick(gba_cpu_t *cpu, unsigned cycles)
{
    Gba *g = &gba_machine;
    unsigned frame = g->frames;
    cycles += gba_bus_pending;
    gba_bus_pending = 0;
    if (cycles && cycles <= gba_bus_until_event) {
        gba_step_slice(g, cycles);
        gba_bus_until_event -= cycles;
        if (gba_bus_until_event) return;
    } else {
        gba_step(g, cycles);
    }
    if (g->frames != frame) gba_host_frame();
    gba_bus_until_event = !s_inside_irq && gba_irq_pending(g) ? 1 : gba_next_event(g);
    irq_poll(cpu);
}

static void wait_cpu(gba_cpu_t *cpu)
{
    Gba *g = &gba_machine;
    while ((g->halted || (!s_inside_irq && gba_bios_waiting(g))) && !cpu->halted) {
        gba_cpu_tick(cpu, gba_next_event(g) - gba_bus_pending);
        if (!s_inside_irq) gba_bios_waiting(g);
    }
}

static inline void bus_tick(gba_cpu_t *cpu, unsigned io)
{
    /* The translator ABI currently charges peripheral progress at bus and
       dispatch boundaries. Ordinary accesses can queue their charge up to
       the next LCD or timer event. MMIO observes the current device state. */
    if (++gba_bus_pending >= gba_bus_until_event || io) gba_cpu_tick(cpu, 0);
}

static inline void read_tick(gba_cpu_t *cpu, uint32_t a)
{
    /* DISPSTAT and VCOUNT only change on scheduled LCD events or MMIO
       writes. Polling can keep its cycles queued until the next event. */
    bus_tick(cpu, a >> 24 == 4 && (a & ~3u) != 0x04000004u);
}

static inline void after_write(gba_cpu_t *cpu, unsigned io)
{
    /* An MMIO write can arm a timer or assert an IRQ. Recompute on the next
       cycle, matching the existing order of the bus write and IRQ poll. */
    if (io) gba_bus_until_event = 0;
    if (gba_machine.halted || gba_machine.wait_mask) wait_cpu(cpu);
}

/* IWRAM is frequently polled. Its mirrors can be read directly, with the
   same alignment and bus latch as the generic reads. */
uint32_t gba_r8(gba_cpu_t *cpu, uint32_t a)
{
    read_tick(cpu, a);
    if (a >> 24 == 3) return gba_machine.iwram[a & 0x7fffu];
    return gba_read8(&gba_machine, a);
}
uint32_t gba_r16(gba_cpu_t *cpu, uint32_t a)
{
    read_tick(cpu, a);
    if (a >> 24 == 3) {
        uint32_t value = gba_le16(gba_machine.iwram + (a & 0x7ffeu));
        gba_machine.bus = value * 0x10001u;
        return value;
    }
    return gba_read16(&gba_machine, a);
}
uint32_t gba_r32(gba_cpu_t *cpu, uint32_t a)
{
    read_tick(cpu, a);
    if (a >> 24 == 3) {
        gba_machine.bus = gba_le32(gba_machine.iwram + (a & 0x7ffcu));
        return gba_machine.bus;
    }
    return gba_read32(&gba_machine, a);
}
void gba_w8(gba_cpu_t *cpu, uint32_t a, uint32_t v)
{
    unsigned io = a >> 24 == 4;
    bus_tick(cpu, io);
    gba_write8(&gba_machine, a, (uint8_t)v);
    after_write(cpu, io);
}
void gba_w16(gba_cpu_t *cpu, uint32_t a, uint32_t v)
{
    unsigned io = a >> 24 == 4;
    bus_tick(cpu, io);
    gba_write16(&gba_machine, a, (uint16_t)v);
    after_write(cpu, io);
}
void gba_w32(gba_cpu_t *cpu, uint32_t a, uint32_t v)
{
    unsigned io = a >> 24 == 4;
    bus_tick(cpu, io);
    gba_write32(&gba_machine, a, v);
    after_write(cpu, io);
}

static void unhandled_fatal(gba_cpu_t *cpu, uint32_t address, const char *why)
{
    const uint8_t *code = gba_guest_ptr(&gba_machine, address, cpu->t ? 2u : 4u);
    cpu->halted = 1;
    cpu->fault_pc = address;
    port_log("gba: %s at %08x (%s), opcode=%08x, lr=%08x, irq=%u\n", why,
             address, cpu->t ? "Thumb" : "ARM",
             code ? (cpu->t ? gba_le16(code) : gba_le32(code)) : 0u, cpu->r[14], s_inside_irq);
    port_exit("unhandled GBA guest address", PORT_EXIT_HALTED);
}

/* --strict-unhandled or GBA_STRICT_UNHANDLED=1: a dispatcher miss stops the run, as before the fallback. */
static int strict_unhandled(void)
{
    static int strict = -1;
    if (strict < 0) {
        int argc = 0;
        char *const *argv = host_args(&argc);
        const char *env = getenv("GBA_STRICT_UNHANDLED");
        strict = env && env[0] == '1';
        for (int k = 0; k < argc && !strict; ++k)
            strict = argv[k] && !strcmp(argv[k], "--strict-unhandled");
    }
    return strict;
}

/* Logs where interpretation starts (not each stepped instruction): every distinct entry once, at most 64. */
static void log_miss(gba_cpu_t *cpu, uint32_t address)
{
    enum { SEEN = 256, LINES = 64 };
    static uint32_t seen[SEEN], lines;
    uint32_t key = address | cpu->t, slot = (key * 2654435761u) >> 24;
    int fresh = address != s_interp_next;
    while (fresh && seen[slot] && seen[slot] != key) slot = (slot + 1) % SEEN;
    if (fresh && !seen[slot] && lines <= LINES) {
        seen[slot] = key;
        if (++lines <= LINES)
            port_log("gba: interpreting untranslated code at %08x (%s), lr=%08x\n",
                     address, cpu->t ? "Thumb" : "ARM", cpu->r[14]);
        else
            port_log("gba: more untranslated entries are interpreted; not logged\n");
    }
}

/* Asked where the guest's next instruction is known. Costs one test until a state is wanted. */
static int state_point(gba_cpu_t *cpu, uint32_t pc, uint32_t t)
{
    return save_state_pending && !s_inside_irq && gba_state_poll(cpu, pc, t, &s_interp_next);
}

void gba_unhandled(gba_cpu_t *cpu, uint32_t address)
{
    /* The dispatcher passes cpu->pc. Translated code passes its own undefined instruction's address. */
    if (address != cpu->pc || strict_unhandled()) {
        unhandled_fatal(cpu, address, "no translated code");
        return;
    }
    if (state_point(cpu, address, cpu->t)) return;
    log_miss(cpu, address);
    if (!gba_interp_step(cpu, &gba_machine)) {
        unhandled_fatal(cpu, address, "undefined instruction");
        return;
    }
    s_interp_next = cpu->pc;
    bus_tick(cpu, 0); /* a loop with no bus access still lets time pass */
}

void gba_swi(gba_cpu_t *cpu, uint32_t n)
{
    uint32_t cpsr = gba_cpsr(cpu);
    gba_cpu_tick(cpu, 1);
    unsigned frame = gba_machine.frames;
    if (!gba_bios_swi(&gba_machine, n, cpu->r, &cpsr)) {
        port_log("gba: unhandled BIOS SWI %02x\n", n);
        port_exit("unhandled GBA BIOS call", PORT_EXIT_HALTED);
        return;
    }
    if (gba_machine.frames != frame) gba_host_frame();
    gba_bus_until_event = 0;
    if (!n) {
        cpu->ctl = cpsr & 0xdf;
        cpu->n = cpu->z = cpu->c = cpu->v = cpu->spsr = 0;
        gba_jump(cpu, cpu->r[15], (cpsr >> 5) & 1);
        cpu->halted = 1; /* unwind translated calls to the dispatcher */
    } else {
        wait_cpu(cpu);
        if (save_state_pending && !s_inside_irq && !cpu->halted) {
            uint32_t back = gba_swi_resume(cpu, n);
            if (back) state_point(cpu, back & ~1u, 1);
        }
    }
}

void gba_cpu_run(void)
{
    gba_cpu_t cpu = {0};
    cpu.ctl = 0x1f;
    cpu.r[13] = 0x03007f00;
    cpu.pc = 0x08000000;
    for (;;) {
        if (state_point(&cpu, cpu.pc, cpu.t)) cpu.halted = 0;
        wait_cpu(&cpu);
        bus_tick(&cpu, 0);
        if (!cpu.t && cpu.pc == 0x08000000 && gba_machine.rom_size >= 4) {
            uint32_t header = gba_le32(gba_machine.rom);
            if ((header & 0xff000000u) == 0xea000000u)
                cpu.pc = 0x08000008u + (uint32_t)((int32_t)(header << 8) >> 6);
        }
        gba_dispatch(&cpu);
        if (cpu.halted) {
            if (cpu.fault_pc) return;
            cpu.halted = 0;
        }
    }
}
