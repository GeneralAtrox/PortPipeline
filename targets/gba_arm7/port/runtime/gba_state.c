/* The GBA kit's save states (base/save_state.h): the whole machine at a moment when the guest's next instruction is known.
 *
 * Translated code calls translated code on the host's own stack, so a game's main loop seldom comes back to
 * gba_cpu_run, and the address it would go on at is not kept while it runs. It is known at three places, the safe
 * points gba_cpu_bridge.c asks at: the top of gba_cpu_run, an interpreted instruction, and a BIOS call made through the
 * compiler's two-instruction wrapper (swi n; bx lr), which goes on at the link register. Games wait for the vertical
 * blank through that wrapper. A game with none of them gets no state: the request is dropped and the log says so.
 * A load gives the CPU the state's registers with "halted" set, so every translated call returns to gba_cpu_run as for
 * a soft reset (SWI 0), which goes on at the state's address. What is between there and the next translated entry is
 * interpreted, so timing after a load can differ by a few cycles from the run the state was taken in.
 *
 * The cartridge's own save is never in a state, and a load leaves it alone.
 * Nearest existing: targets/n64_mips/port/runtime/n64_state.c (the same provider for an interpreter-shaped CPU). */
#include "gba_port.h"
#include "gba_state.h"
#include "base.h"
#include "save_state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { DROP_AFTER = 300 }; /* vertical blanks a request waits for a safe point */
static gba_cpu_t *s_cpu;   /* at a safe point only: pc and t set */
static uint32_t *s_interp_next;
static unsigned s_waited;

static const char *identity(void)
{
    static char id[80];
    if (!id[0]) {
        uint32_t h = 2166136261u;
        for (size_t i = 0; i < gba_machine.rom_size; ++i) h = (h ^ gba_machine.rom[i]) * 16777619u;
        sprintf_s(id, sizeof id, "ARM7-v1-%08x-%u-%u", h, (unsigned)sizeof(Gba), (unsigned)gba_machine.save_type);
    }
    return id;
}

/* What belongs to this process, not to the guest: from is the machine now */
static void keep_host(Gba *g, const Gba *from)
{
    memcpy(g->save, from->save, sizeof g->save);
    g->save_dirty = from->save_dirty;
    g->rom = from->rom, g->bios = from->bios, g->rom_size = from->rom_size;
    g->save_name = from->save_name, g->rtc_clock = from->rtc_clock;
    g->capture = from->capture, g->capture_user = from->capture_user;
    g->audio = from->audio, g->audio_user = from->audio_user;
    g->skip_video = from->skip_video;
    g->ppu_clock = from->ppu_clock, g->ppu_ticks = from->ppu_ticks;
}

static int save(SaveStateOut *out)
{
    static const Gba none = {0};
    uint32_t bus[3] = {gba_bus_pending, gba_bus_until_event, *s_interp_next};
    Gba *g = malloc(sizeof *g);
    int ok;
    if (!s_cpu || !g) {
        free(g);
        return 0;
    }
    *g = gba_machine;
    keep_host(g, &none);
    ok = save_state_block(out, "ARM7", 1, s_cpu, sizeof *s_cpu) && save_state_block(out, "BUS", 1, bus, sizeof bus) &&
         save_state_block(out, "MACHINE", 1, g, sizeof *g);
    free(g);
    return ok;
}

static int load(const SaveStateIn *in)
{
    u32 n_cpu = 0, n_bus = 0, n_machine = 0;
    const u8 *cpu = save_state_find(in, "ARM7", 1, &n_cpu), *bus = save_state_find(in, "BUS", 1, &n_bus);
    const u8 *machine = save_state_find(in, "MACHINE", 1, &n_machine);
    uint32_t words[3];
    Gba *now;
    if (!s_cpu || !cpu || !bus || !machine || n_cpu != sizeof *s_cpu || n_bus != sizeof words || n_machine != sizeof(Gba)) return 0;
    now = malloc(sizeof *now);
    if (!now) return 0;
    *now = gba_machine;
    memcpy(&gba_machine, machine, sizeof gba_machine);
    keep_host(&gba_machine, now);
    free(now);
    memcpy(s_cpu, cpu, sizeof *s_cpu);
    memcpy(words, bus, sizeof words);
    gba_bus_pending = words[0], gba_bus_until_event = words[1], *s_interp_next = words[2];
    return 1;
}

int gba_state_poll(gba_cpu_t *cpu, uint32_t pc, uint32_t t, uint32_t *interp_next)
{
    gba_cpu_t at = *cpu;
    int loaded;
    at.pc = pc, at.t = t, at.halted = 0;
    s_cpu = &at, s_interp_next = interp_next;
    loaded = save_state_poll();
    s_cpu = NULL;
    s_waited = 0;
    if (!loaded) return 0;
    *cpu = at;
    cpu->halted = 1; /* unwind translated calls to gba_cpu_run */
    return 1;
}

/* The Thumb code at a, or 0 where the cartridge has none */
static unsigned thumb(uint32_t a)
{
    const uint8_t *p = a >> 24 == 8 || a >> 24 == 9 ? gba_guest_ptr(&gba_machine, a, 2) : NULL;
    return p ? gba_le16(p) : 0;
}

/* Where a BIOS call goes on, when the link register shows it was made by the wrapper: a BL to "movs rX, #imm ...;
 * swi n; bx lr". Returns the address with the Thumb bit, 0 when it cannot be told. */
uint32_t gba_swi_resume(const gba_cpu_t *cpu, uint32_t n)
{
    uint32_t back = cpu->r[14], at = (back & ~1u) - 4u, target;
    unsigned high = thumb(at), low = thumb(at + 2);
    if (!(back & 1) || (high & 0xf800) != 0xf000 || (low & 0xf800) != 0xf800) return 0;
    target = at + 4u + (((high & 0x7ffu) ^ 0x400u) - 0x400u) * 4096u + (low & 0x7ffu) * 2u;
    for (unsigned k = 0; k < 4; ++k, target += 2) {
        unsigned op = thumb(target);
        if (op == (0xdf00u | (n & 255u))) return thumb(target + 2) == 0x4770 ? back : 0;
        if ((op & 0xf800) != 0x2000) return 0;
    }
    return 0;
}

void gba_state_frame(unsigned frame)
{
    save_state_tick(frame);
    if (!save_state_pending) s_waited = 0;
    else if (++s_waited > DROP_AFTER) {
        s_waited = 0;
        save_state_drop("the game never came to a point where its next instruction is known");
    }
}

void gba_state_register(void)
{
    static const SaveStateProvider provider = {identity, save, load};
    save_state_provider(&provider);
}
