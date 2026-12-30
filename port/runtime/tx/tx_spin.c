/* The spin words of translator C (game.json's sources name one with port_spin_word) and the display's SPG_STATUS: see
 * rd32 in tx_rt.c. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "platform.h"
#include "port.h"
#include "dc_qa_snapshot.h"
#include "tx_rt.h"
#include "../aica_arm.h"
#ifdef __has_include
#if __has_include("tx_ram_direct.h")
#include "tx_ram_direct.h" /* gen_port's tools/tx_frame.py: PORT_TX_RAM_DIRECT, the spin words ram_direct knew of */
#endif
#endif
#include "dc_rewind_region.h"

/* A word the game busy-waits on until an interrupt handler changes it (the game's sources name it: port_spin_word),
 * in a loop the judge's TcSpin cannot turn into tc_spin (it stores counters each pass). Read SPIN_READS times
 * unchanged within one vertical blank, the read waits for the next one, as the interrupt comes while the console
 * spins (sdk/ac_digi.c's rule for a polled voice). Up to SPIN_WORDS words; none unless a game names one. */
#define SPIN_WORDS 4
#define SPIN_READS 64u
#define AREA_MASK 0x1fffffffu
volatile int port_tx_spin_on; /* tx_rt.c's rd32 looks a word up while one is named */
/* tc_rt_inline.h's rd32 goes out of line only for an address these match: a game that named one word used to send every
 * read of translated C through two calls (14% of the samples of a game's fight). With no words named, the mask just
 * matches the PVR words handled here and a few neighbouring registers. */
#define SPG_STATUS 0x005f810cu
#define PVR_READ_MASK (AREA_MASK & ~((SPG_STATUS ^ PVR_CHIP_ID) | (SPG_STATUS ^ PVR_CHIP_REVISION)))
u32 port_tx_spin_bits = SPG_STATUS & PVR_READ_MASK, port_tx_spin_mask = PVR_READ_MASK;
static u32 g_spin_word[SPIN_WORDS] = {AREA_MASK, AREA_MASK, AREA_MASK, AREA_MASK}, g_spin_value[SPIN_WORDS],
                                      g_spin_reads[SPIN_WORDS], g_spin_blank[SPIN_WORDS];

/* The sound RAM (physical 0x00800000..0x009fffff, any area) while port_tx_sound_poll is on (runtime/aica_trap.c). */
#define SOUND_BASE 0x00800000u
#define SOUND_MASK 0x1fe00000u
static int g_sound;
static u32 g_sound_last = AREA_MASK;

/* SPG_STATUS (physical 0x005f810c, any area): the display's beam position, which a game waits on for a new frame (a game waits for
 * the scan line field, mask 0x3ff, to reach 0 and leave it; another reads the field bit). The
 * port has no beam, so the kit's frame clock drives it: the first read after each vertical blank gives line 0, each
 * further read within that blank moves the line on by one (0..SPG_LINES-1, an NTSC frame's 525), and the read that
 * would pass the last line waits for the kit's next vertical blank and gives line 0. The vertical sync bit is set from
 * the first blank line and the field bit flips each frame, as sdk/kamui_hw.c's SYNC_STATUS. A game reading it a few
 * times a frame never waits; a busy-poll waits at most one frame, on the real clock or the fixed one alike. The judge
 * keeps the register as storage (TcHw.block): a function that polls it is unproven, as before. */
#define SPG_LINES 525u
#define SPG_BLANK_LINE 480u
#define SPG_VSYNC 0x2000u
#define SPG_FIELD 0x400u
static u32 g_spg_line, g_spg_field, g_spg_blank = 0xffffffffu;

static u32 spg_read(void)
{
    u32 blank = port_vblank_count();
    int rollover = blank == g_spg_blank && ++g_spg_line >= SPG_LINES;
    u32 rollover_status = g_spg_field ? 0u : SPG_FIELD;
    if (rollover) {
        port_wait_vblank();
        blank = port_vblank_count();
    }
    if (blank != g_spg_blank) {
        g_spg_blank = blank;
        g_spg_line = 0u;
        g_spg_field ^= 1u;
    }
    /* Vblank callbacks can already have sampled and advanced the new frame's beam. */
    if (rollover) return rollover_status;
    return g_spg_line | (g_spg_line >= SPG_BLANK_LINE ? SPG_VSYNC : 0u) | (g_spg_field ? SPG_FIELD : 0u);
}

/* rd32's out-of-line pattern: the bits the PVR reads, every named word and (g_sound) the sound RAM share. */
static void set_pattern(void)
{
    u32 base = g_sound ? SOUND_BASE : g_spin_word[0], mask = g_sound ? SOUND_MASK : AREA_MASK;
    mask &= PVR_READ_MASK & ~(SPG_STATUS ^ base);
    for (int j = 0; j < SPIN_WORDS && g_spin_word[j] != AREA_MASK; j++) mask &= ~(g_spin_word[j] ^ base);
    port_tx_spin_mask = mask;
    port_tx_spin_bits = base & mask;
    port_tx_spin_on = 1;
}

/* A build with ram_direct reads constant RAM words without asking here, but for the spin words its generator found in
 * game.json and the game's sources: naming another would leave its waits unanswered, so it stops the game. */
static void known_word(u32 addr)
{
#ifdef PORT_TX_RAM_DIRECT
    static const u32 known[] = {PORT_TX_RAM_DIRECT};
    for (u32 i = 0; i < sizeof known / sizeof known[0]; i++)
        if (known[i] == (addr & AREA_MASK)) return;
    port_log("tx: spin word %08x is not one this build's ram_direct knew: list it in game.json spin_words\n", addr);
    port_exit("a spin word this build reads directly", 4);
#else
    (void)addr;
#endif
}

/* tc_rt_inline.h's TCX_SLOT_CHECK: a stack word whose local and RAM differ, so frame_locals would have changed the game. */
void port_tx_slot_bad(u32 addr, u32 local, u32 ram)
{
    static u32 logged;
    if (logged++ < 32u) port_log("tx: frame_locals: stack word %08x holds %08x, its local %08x\n", addr, ram, local);
}

void port_spin_word(u32 addr)
{
    known_word(addr);
    for (int i = 0; i < SPIN_WORDS; i++) {
        if (g_spin_word[i] != AREA_MASK && g_spin_word[i] != (addr & AREA_MASK)) continue;
        g_spin_word[i] = addr & AREA_MASK;
        set_pattern();
        port_log("tx: spin word %08x: a read unchanged %u times within a vertical blank waits for the next\n", addr,
                 SPIN_READS);
        return;
    }
    port_log("tx: spin word %08x not kept (%d words at most)\n", addr, SPIN_WORDS);
}

/* The game's own sound driver runs on the kit's ARM7 (aica_trap.c): a 32-bit read of the sound RAM by translator C is
 * looked at, and the same word read twice in a row (a wait on a word the driver sets) lets the driver's time pass
 * (aica_arm_poll: a slice ahead of the mix, at most a blank's worth, then the next vertical blank), as Power Stone
 * 2's accessor does for the words it knows. A copy reads each word once, so it runs no ARM. Off: as before. */
void port_tx_sound_poll(int on)
{
    if (g_sound == !!on) return;
    g_sound = !!on;
    g_sound_last = AREA_MASK;
    set_pattern();
    port_log("tx: sound-RAM waits %s\n", on ? "let the ARM7's driver run" : "off");
}

static u32 sound_read(u32 addr, u32 value)
{
    if ((addr & AREA_MASK) != g_sound_last) {
        g_sound_last = addr & AREA_MASK;
        return value;
    }
    aica_arm_poll();
    return *(const volatile u32 *)(uintptr_t)addr;
}

static u32 spin_read(int i, u32 addr, u32 value)
{
    u32 blank = port_vblank_count();
    if (value != g_spin_value[i] || blank != g_spin_blank[i]) {
        g_spin_value[i] = value;
        g_spin_blank[i] = blank;
        g_spin_reads[i] = 0;
    } else if (++g_spin_reads[i] >= SPIN_READS) {
        port_wait_vblank();
        g_spin_reads[i] = 0;
        g_spin_blank[i] = port_vblank_count();
        value = *(const volatile u32 *)(uintptr_t)addr;
        g_spin_value[i] = value;
    }
    return value;
}

u32 port_tx_spin_read(u32 addr, u32 value)
{
    u32 phys = addr & AREA_MASK;
    if (phys == SPG_STATUS) return spg_read();
    /* A board reset can clear the backing words. The chip identity is read-only. */
    if (phys == PVR_CHIP_ID) return PVR_CHIP_ID_VALUE;
    if (phys == PVR_CHIP_REVISION) return PVR_CHIP_REVISION_VALUE;
    if (g_sound && ((addr & AREA_MASK) - SOUND_BASE) < 0x00200000u) return sound_read(addr, value);
    for (int i = 0; i < SPIN_WORDS && g_spin_word[i] != AREA_MASK; i++)
        if ((addr & AREA_MASK) == g_spin_word[i]) return spin_read(i, addr, value);
    return value;
}

/* A tight wait on a word (port/tools/tx_spin_poll.py, every Dreamcast build): a loop of translated C whose pass only reads
 * one constant RAM address, `do { } while (r4 == rd32(K));`, reads it here. The same address read SPIN_READS times
 * unchanged within one vertical blank waits for the next one and reads it again (spin_read's rule, with no word named:
 * Kamui's kmStopDisplayFrameBuffer waits on the frame count its vertical-blank handler steps). */
#define POLL_LOGGED_WORDS 16
u32 port_tx_spin_poll_at(u32 addr, u32 value, u32 size, u32 pc, u32 pr)
{
    static u32 last_addr = AREA_MASK, last_value, last_blank, reads, logged[POLL_LOGGED_WORDS];
    static int nlogged;
    u32 blank = port_vblank_count();
    if (addr != last_addr || value != last_value || blank != last_blank) {
        last_addr = addr, last_value = value, last_blank = blank, reads = 0;
        return value;
    }
    if (++reads < SPIN_READS) return value;
    {
        int i = 0;
        while (i < nlogged && logged[i] != addr) i++;
        if (i == nlogged && nlogged < POLL_LOGGED_WORDS) {
            logged[nlogged++] = addr;
            port_log("tx: wait on %08x: read unchanged %u times within a vertical blank, the next waits for the next "
                     "blank\n", addr, SPIN_READS);
        }
    }
    if (pc) dc_snapshot_spin(pc, pr);
    else port_wait_vblank();
    reads = 0;
    last_blank = port_vblank_count();
    value = size == 1u ? *(const volatile u8 *)(uintptr_t)addr : size == 2u ? *(const volatile u16 *)(uintptr_t)addr
                       : *(const volatile u32 *)(uintptr_t)addr;
    last_value = value;
    return value;
}

u32 port_tx_spin_poll(u32 addr, u32 value, u32 size)
{
    return port_tx_spin_poll_at(addr, value, size, 0, 0);
}

/* A poll by call: a guest call, or a short cycle of calls, made again and again with the same arguments and giving the
 * same results, with no other guest call or store-queue write between, is a loop waiting for an interrupt to change what
 * it reads. A drive library's retry loop around a read request is one: its delay loop between tries counts a register
 * down, which the C compiler drops, so no time passed and the vertical blank whose handler frees the drive never came
 * (Hydro Thunder's race load gave up after 20000 tries within one blank). A loop may check for a free slot, then invoke
 * an idle callback while waiting for a vertical-blank handler to release one. Each call is an event when it returns (a
 * call made inside another comes first); an event equal to the one CYCLE_MAX or fewer before it, with exactly that many
 * calls started between and no store-queue write, continues a cycle of that length. A single call that makes no call
 * is the cycle of one. POLL_CALLS such events in a row within one vertical blank and the next waits for the next blank,
 * as spin_read does for a word.
 * A longer cycle can also be work whose progress the arguments do not show (a cursor in r8..r14, a bit reader's
 * position in RAM), so it must also leave r8..r14 and guest RAM unchanged: RAM is copied when the run is reached and
 * compared CONFIRM_CYCLES cycles later, at the same point of the cycle. A cycle that changed it is work, and no longer
 * cycle is taken for a wait until the next blank; at most COPIES_A_BLANK copies are made in one. Nothing of this runs
 * until a run is reached. Each first call of a cycle is logged once. */
#define POLL_CALLS 256u
#define POLL_LOGGED 16
#define CYCLE_MAX 4u
#define RING 8u /* a power of two above CYCLE_MAX */
#define CONFIRM_CYCLES 16u
#define COPIES_A_BLANK 2u
/* Restoring a suspended polling loop must also restore its call sequence. */
uint32_t port_tx_call_seq = 0;

typedef struct {
    u32 target, seq;
    PortTcArgs a;
    PortTcRet r;
    u32 gs[7]; /* r8..r14 after it */
} PollEvent;

static int same_event(const PollEvent *e, u32 target, const PortTcArgs *a, const PortTcRet *r, u32 period)
{
    return e->target == target && !memcmp(&e->r, r, sizeof *r) && !memcmp(e->a.r, a->r, sizeof a->r) &&
           !memcmp(e->a.fr, a->fr, sizeof a->fr) && !memcmp(e->a.s, a->s, sizeof a->s) &&
           (period == 1u || !memcmp(e->gs, port_sh4_gs, sizeof e->gs));
}

static u8 *ram_copy(void);

void port_tx_poll_call(u32 target, const PortTcArgs *a, const PortTcRet *result, u32 seq)
{
    static PollEvent ring[RING];
    static u32 n, period, run, last_blank, copies, work_blank, logged[POLL_LOGGED];
    static int nlogged, work_logged;
    u32 now = port_tx_call_seq, blank = port_vblank_count();
    (void)seq; /* the call's own number: now - seq is the calls it made */
    if (blank != last_blank) n = 0, period = 0, run = 0, copies = 0;
    last_blank = blank;
    if (period && !(n > period && same_event(&ring[(n - period) % RING], target, a, result, period) &&
                    now - ring[(n - period) % RING].seq == period))
        period = 0, run = 0;
    for (u32 p = 1u; !period && p <= CYCLE_MAX && p < n + 1u; p++) {
        const PollEvent *e = &ring[(n - p) % RING];
        if (n >= p && same_event(e, target, a, result, p) && now - e->seq == p) period = p, run = 0;
    }
    PollEvent *e = &ring[n % RING];
    e->target = target, e->seq = now, e->a = *a, e->r = *result;
    memcpy(e->gs, port_sh4_gs, sizeof e->gs);
    n++;
    if (!period || ++run < POLL_CALLS) return;
    if (period > 1u) {
        u8 *copy = work_blank == blank + 1u ? NULL : ram_copy();
        const u8 *ram = (const u8 *)(uintptr_t)GUEST_RAM_BASE;
        if (!copy) return;
        if (run == POLL_CALLS) {
            if (copies++ < COPIES_A_BLANK) memcpy(copy, ram, GUEST_RAM_SIZE);
            else work_blank = blank + 1u;
            return;
        }
        if (run < POLL_CALLS + period * CONFIRM_CYCLES) return;
        if (memcmp(copy, ram, GUEST_RAM_SIZE)) {
            work_blank = blank + 1u;
            if (!work_logged++)
                port_log("tx: a cycle of %u calls ending at %08x changed guest RAM between its rounds: work, not a wait "
                         "(logged once)\n", period, target);
            return;
        }
    }
    int i = 0;
    while (i < nlogged && logged[i] != target) i++;
    if (i == nlogged && nlogged < POLL_LOGGED) {
        logged[nlogged++] = target;
        port_log("tx: call %08x polled in a cycle of %u call(s) %u times within a vertical blank (same arguments, same "
                 "results%s): the next waits for the next blank\n", target, period, run,
                 period > 1u ? ", r8..r14 and RAM unchanged" : "");
    }
    port_wait_vblank();
    n = 0, period = 0, run = 0;
    last_blank = port_vblank_count();
}

/* Readable C's way to a spin word (gen_port.py: game.json spin_words): the word's address, after one read of it counted
 * as translator C's rd32 counts it, so a readable loop waiting on it waits for the next vertical blank as the
 * translated loop does. Named on first use, so the game's sources need not call port_spin_word for it. */
volatile void *port_rd_spin(unsigned int addr)
{
    static u32 named[SPIN_WORDS];
    static int nnamed;
    int i = 0;
    while (i < nnamed && named[i] != (addr & AREA_MASK)) i++;
    if (i == nnamed && nnamed < SPIN_WORDS) {
        port_spin_word(addr);
        named[nnamed++] = addr & AREA_MASK;
    }
    port_tx_spin_read(addr, *(const volatile u32 *)(uintptr_t)addr);
    return (volatile void *)(uintptr_t)addr;
}

/* Host memory, outside the rewind region: the copy of guest RAM a long poll cycle is checked against. */
#pragma data_seg()
#pragma bss_seg()
static u8 *g_ram_copy;
static int g_ram_copy_failed;

static u8 *ram_copy(void)
{
    if (!g_ram_copy && !g_ram_copy_failed) {
        g_ram_copy = (u8 *)malloc(GUEST_RAM_SIZE);
        g_ram_copy_failed = !g_ram_copy;
    }
    return g_ram_copy;
}
