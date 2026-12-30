/* The external interface (0xcc006800) has three channels with five registers each.
 * Slot A is a 59-block flash card at channel 0, device 0. Channel 0, device 1 answers
 * SRAM with a valid retail image (stereo, English); its IPL ROM and clock read zero.
 *
 * Nearest existing: port/base/clock.c supplies atomic, replay-aware save files. */
#include "save_trace.h"
#include "gc_rewind_internal.h"
#include <string.h>
#include "gc.h"
#include "base.h"

#define EXI_BASE 0x6800u
#define EXI_STRIDE 0x14u
#define EXI_SELECT 0x380u
#define EXI_SLOT_A 0x80u
#define EXI_IPL 0x100u
#define EXI_FLAGS 0x80Au
#define EXI_MASKS 0x405u
#define EXI_CARD_INT 0x02u
#define EXI_TRANSFER_INT 0x08u
#define EXI_PRESENT 0x1000u

#define CARD_SECTOR 0x2000u
#define CARD_PAGE 0x200u
#define CARD_READY 0x41u

/* SRAM sits at device address 0x800004 (command 0x20000100 + offset * 0x40). */
#define SRAM_BASE 0x800004u
#define SRAM_SIZE 0x40u
#define SRAM_FLAGS 0x2cu /* retail default: bit 2 stereo, bits 3 and 5 as shipped */
#define SRAM_FLASH_ID 0x14u  /* OSSramEx.flashID[0], 12 bytes */
#define SRAM_FLASH_SUM 0x3au /* OSSramEx.flashIDCheckSum[0] = ~sum(flashID[0]) */

enum {
    CARD_GET_ID = 0x00, CARD_READ_ARRAY = 0x52, CARD_INTERRUPT = 0x81,
    CARD_READ_STATUS = 0x83, CARD_CHIP_ID = 0x85, CARD_CLEAR_STATUS = 0x89,
    CARD_ERASE_SECTOR = 0xF1, CARD_PROGRAM = 0xF2, CARD_ERASE_ALL = 0xF4
};

static u32 s_transfers, s_dma_bytes;
static u8 s_saved_card[GC_CARD_SIZE];
static int s_replaying;
static struct {
    u8 data[GC_CARD_SIZE];
    u8 undo[GC_CARD_SIZE];
    u32 position, address, programmed;
    u8 flash_id[12];
    u8 command, status, interrupt_enabled, interrupt_pending;
    const char *label;
    int present;
} s_card;

static struct {
    u8 sram[SRAM_SIZE];
    u32 command, position, cursor;
    int ready, in_sram;
} s_ipl;

static void put16(u8 *p, u32 value)
{
    p[0] = (u8)(value >> 8);
    p[1] = (u8)value;
}

/* OSSram: checkSum and checkSumInv cover the big-endian words at 0x0c..0x13, which
 * hold counterBias, displayOffsetH, ntd, language (0 = English) and flags. */
static void sram_open(void)
{
    u32 sum = 0, inverse = 0;
    u8 flash_sum = 0;
    if (s_ipl.ready) return;
    s_ipl.ready = 1;
    (void)gc_exi_mount_card();
    memset(s_ipl.sram, 0, sizeof s_ipl.sram);
    s_ipl.sram[0x13] = SRAM_FLAGS;
    memcpy(s_ipl.sram + SRAM_FLASH_ID, s_card.flash_id, sizeof s_card.flash_id);
    for (u32 i = 0; i < 12u; i++) flash_sum = (u8)(flash_sum + s_card.flash_id[i]);
    s_ipl.sram[SRAM_FLASH_SUM] = (u8)~flash_sum;
    for (u32 i = 0x0cu; i < 0x14u; i += 2) {
        const u32 word = (u32)s_ipl.sram[i] << 8 | s_ipl.sram[i + 1];
        sum += word;
        inverse += word ^ 0xffffu;
    }
    put16(s_ipl.sram, sum & 0xffffu);
    put16(s_ipl.sram + 2, inverse & 0xffffu);
}

/* The first four bytes after select are the command; later bytes move SRAM data. */
static u8 ipl_byte(u8 data, int write)
{
    if (s_ipl.position < 4u) {
        s_ipl.command = s_ipl.command << 8 | data;
        if (++s_ipl.position == 4u) {
            const u32 address = (s_ipl.command & 0x7fffffffu) >> 6;
            s_ipl.in_sram = address >= SRAM_BASE && address < SRAM_BASE + SRAM_SIZE;
            s_ipl.cursor = address - SRAM_BASE;
        }
        return 0;
    }
    if (!s_ipl.in_sram) return 0;
    {
        u8 *cell = &s_ipl.sram[s_ipl.cursor++ & (SRAM_SIZE - 1u)];
        if (write && (s_ipl.command & 0x80000000u)) *cell = data;
        return *cell;
    }
}

int gc_exi_mount_card(void)
{
    if (!s_card.present) {
#ifdef TC_GC_PORT
        gc_rewind_barrier(); /* never return to before a mount */
#endif
        if (!gc_card_open(s_card.data, s_card.flash_id, &s_card.label)) return 0;
        if (s_replaying) memcpy(s_saved_card, s_card.data, sizeof s_saved_card);
        s_card.present = 1;
        s_card.status = CARD_READY;
    }
    return 1;
}

static void card_save(u32 start, u32 length, u8 error)
{
#ifdef TC_GC_PORT
    gc_rewind_barrier(); /* synchronous write, including rollback on failure */
#endif
    if (!s_replaying && !gc_card_save(s_card.data)) {
        memcpy(s_card.data + start, s_card.undo, length);
        s_card.status |= error;
        port_log("exi: could not write MemoryCardA.raw\n");
    }
    s_card.interrupt_pending = 1;
}

/* Flash changes become visible when the host releases chip select. */
static void card_deselect(void)
{
    if (s_card.command == CARD_PROGRAM && s_card.programmed) {
        const u32 page = s_card.address & ~(CARD_PAGE - 1u);
        card_save(page, CARD_PAGE, 0x08u);
    } else if ((s_card.command == CARD_ERASE_SECTOR || s_card.command == CARD_ERASE_ALL) &&
               s_card.position >= 3u) {
        const u32 start = s_card.command == CARD_ERASE_ALL ? 0u : s_card.address & ~(CARD_SECTOR - 1u);
        const u32 length = s_card.command == CARD_ERASE_ALL ? GC_CARD_SIZE : CARD_SECTOR;
        memcpy(s_card.undo, s_card.data + start, length);
        memset(s_card.data + start, 0xff, length);
        card_save(start, length, 0x10u);
    }
}

static u32 card_next_byte(u32 address)
{
    return (address & ~(CARD_PAGE - 1u)) | ((address + 1u) & (CARD_PAGE - 1u));
}

static void card_program(u8 data)
{
    if (!s_card.programmed) {
        const u32 page = s_card.address & ~(CARD_PAGE - 1u);
        memcpy(s_card.undo, s_card.data + page, CARD_PAGE);
    }
    s_card.programmed = 1;
    s_card.data[s_card.address] &= data;
    s_card.address = card_next_byte(s_card.address);
}

static void card_address(u32 position, u8 data)
{
    if (position == 1u) s_card.address = (u32)data << 17;
    else if (position == 2u) s_card.address |= (u32)data << 9;
    else if (position == 3u) s_card.address |= ((u32)data & 3u) << 7;
    else if (position == 4u) s_card.address |= (u32)data & 0x7fu;
    s_card.address &= GC_CARD_SIZE - 1u;
}

static u8 card_byte(u8 data)
{
    const u32 pos = s_card.position++;
    if (!pos) {
        s_card.command = data;
        if (data == CARD_CLEAR_STATUS) {
            s_card.status = CARD_READY;
            s_card.interrupt_pending = 0;
        }
        return 0xffu;
    }
    switch (s_card.command) {
    case CARD_GET_ID:
        if (pos == 1u) return 0x80u;
        return (u8)(GC_CARD_MBITS >> (24u - ((pos - 2u) & 3u) * 8u));
    case CARD_CHIP_ID:
        return pos == 1u || !(pos & 1u) ? 0xc2u : 0x21u;
    case CARD_READ_STATUS:
        return s_card.status;
    case CARD_INTERRUPT:
        if (pos == 1u) s_card.interrupt_enabled = data & 1u;
        break;
    case CARD_READ_ARRAY:
        if (pos <= 4u) card_address(pos, data);
        if (pos >= 9u) {
            const u8 value = s_card.data[s_card.address];
            s_card.address = card_next_byte(s_card.address);
            return value;
        }
        break;
    case CARD_PROGRAM:
        if (pos <= 4u) card_address(pos, data);
        else card_program(data);
        break;
    case CARD_ERASE_SECTOR:
        if (pos <= 2u) card_address(pos, data);
        break;
    }
    return 0xffu;
}

static void exi_irq(int defer)
{
    int on = 0;
    if (s_card.interrupt_enabled && s_card.interrupt_pending)
        gc_reg_set(EXI_BASE, gc_reg(EXI_BASE, 4) | EXI_CARD_INT, 4);
    for (u32 ch = 0; ch < 3u; ch++) {
        const u32 csr = gc_reg(EXI_BASE + ch * EXI_STRIDE, 4);
        on |= ((csr >> 1) & csr & EXI_MASKS) != 0;
    }
    if (on && defer) gc_irq_raise_later(GC_PI_EXI);
    else gc_irq_level(GC_PI_EXI, on);
}

/* Keep physical offsets even before a newly created GCI has a directory
 * entry. Bound the BAT walk since a partially written card may contain loops. */
static u32 trace_word(const u8 *p) { return (u32)p[0] << 8 | p[1]; }

static void trace_card(const char *op, u32 buf, u32 length)
{
    u32 block = s_card.address / CARD_SECTOR;
    if (block >= 5u) {
        const u8 *dir = s_card.data + CARD_SECTOR, *bat = dir + 2u * CARD_SECTOR;
        if ((s16)(trace_word(dir + CARD_SECTOR + 0x1ffa) - trace_word(dir + 0x1ffa)) > 0) dir += CARD_SECTOR;
        if ((s16)(trace_word(bat + CARD_SECTOR + 4) - trace_word(bat + 4)) > 0) bat += CARD_SECTOR;
        for (u32 i = 0; i < 127u; i++) {
            const u8 *entry = dir + i * 64u;
            u32 at = trace_word(entry + 54);
            if (*entry == 0xff) continue;
            for (u32 j = 0; j < GC_CARD_SIZE / CARD_SECTOR && at >= 5u && at < GC_CARD_SIZE / CARD_SECTOR; j++) {
                if (at == block) {
                    SAVE_TRACE("gamecube", op, (const char *)entry + 8, 32, buf, s_card.address, length,
                               "\"gci_offset\":%u", 64u + j * CARD_SECTOR + s_card.address % CARD_SECTOR);
                    return;
                }
                at = trace_word(bat + at * 2u);
            }
        }
    }
    SAVE_TRACE("gamecube", op, "MemoryCardA.raw", 32, buf, s_card.address, length, "");
}

static void exi_transfer(u32 base, u32 control)
{
    const u32 rw = (control >> 2) & 3u;
    const int card = base == EXI_BASE && (gc_reg(base, 4) & EXI_SELECT) == EXI_SLOT_A;
    const int ipl = base == EXI_BASE && (gc_reg(base, 4) & EXI_SELECT) == EXI_IPL;
    if (control & 2u) {
        const u32 length = gc_reg(base + 8u, 4);
        u8 *p = gc_ram(gc_reg(base + 4u, 4), length);
        s_dma_bytes += length;
        if (!p) return;
        if (card && s_card.command == CARD_READ_ARRAY && s_card.position >= 5u && rw == 0u) {
            if (port_save_trace) trace_card("read", gc_reg(base + 4u, 4), length);
            for (u32 i = 0; i < length; i++) p[i] = s_card.data[(s_card.address + i) & (GC_CARD_SIZE - 1u)];
            s_card.address = (s_card.address + length) & (GC_CARD_SIZE - 1u);
            gc_mem_dma(gc_reg(base + 4u, 4), length, "exi card");
        } else if (card && s_card.command == CARD_PROGRAM && s_card.position >= 5u && rw == 1u) {
            if (port_save_trace) trace_card("write", gc_reg(base + 4u, 4), length);
            for (u32 i = 0; i < length; i++) card_program(p[i]);
        } else if (ipl && s_ipl.position >= 4u) {
            for (u32 i = 0; i < length; i++) {
                const u8 reply = ipl_byte(rw ? p[i] : 0u, rw != 0u);
                if (!rw) p[i] = reply;
            }
        } else if (!rw) {
            memset(p, card ? 0xff : 0, length);
        }
    } else if (card || ipl) {
        const u32 length = ((control >> 4) & 3u) + 1u;
        const u32 data = gc_reg(base + 0x10u, 4);
        u32 result = 0;
        for (u32 i = 0; i < length; i++) {
            const u32 shift = 24u - 8u * i;
            const u8 out = rw ? (u8)(data >> shift) : (u8)(card ? 0xffu : 0u);
            const u8 reply = card ? card_byte(out) : ipl_byte(out, rw != 0u);
            result |= (u32)reply << shift;
        }
        if (rw != 1u) gc_reg_set(base + 0x10u, result, 4);
    } else if (!rw) {
        gc_reg_set(base + 0x10u, 0, 4);
    }
}

int gc_exi_write(u32 off, u32 v, int size)
{
    const u32 ch = (off - EXI_BASE) / EXI_STRIDE, reg = (off - EXI_BASE) % EXI_STRIDE;
    const u32 base = EXI_BASE + ch * EXI_STRIDE;
    if (ch > 2u || size != 4) return 0;
    if (!reg) {
        const u32 old = gc_reg(off, 4);
        const int deselect = ch == 0u && (old & EXI_SELECT) == EXI_SLOT_A && (v & EXI_SELECT) != EXI_SLOT_A;
        if (ch == 0u) {
            (void)gc_exi_mount_card();
            if (deselect) card_deselect();
            if ((old & EXI_SELECT) != EXI_SLOT_A && (v & EXI_SELECT) == EXI_SLOT_A) {
                s_card.position = 0;
                s_card.address = 0;
                s_card.programmed = 0;
                s_card.command = 0;
            }
            if ((old & EXI_SELECT) != EXI_IPL && (v & EXI_SELECT) == EXI_IPL) {
                sram_open();
                s_ipl.position = 0;
                s_ipl.command = 0;
            }
        }
        gc_reg_set(off, (old & EXI_FLAGS & ~v) | (v & ~(EXI_FLAGS | EXI_PRESENT)), 4);
        exi_irq(deselect && s_card.interrupt_pending);
        return 1;
    }
    if (reg == 0x0cu && (v & 1u)) {
        exi_transfer(base, v);
        s_transfers++;
        gc_reg_set(off, v & ~1u, 4);
        gc_reg_set(base, gc_reg(base, 4) | EXI_TRANSFER_INT, 4);
        exi_irq(1);
        return 1;
    }
    return 0;
}

int gc_exi_read(u32 off, int size, u32 *v)
{
    const u32 ch = (off - EXI_BASE) / EXI_STRIDE, reg = (off - EXI_BASE) % EXI_STRIDE;
    if (ch > 2u || size != 4 || reg != 0u) return 0;
    if (ch == 0u) (void)gc_exi_mount_card();
    *v = gc_reg(off, 4) & ~EXI_PRESENT;
    if (ch == 0u && s_card.present) *v |= EXI_PRESENT;
    return 1;
}

void gc_exi_report(void)
{
    port_log("exi: %u transfers, %u bytes by DMA (%s, no IPL ROM)\n", s_transfers, s_dma_bytes,
             s_card.present ? s_card.label : "Slot A unused");
}

/* Cold loads replay guest card transactions against a disposable copy.
 * The player's backing and current card contents never roll back. */
void gc_card_replay(int begin)
{
    s_replaying = begin;
    if (!s_card.present) return;
    if (begin) {
        memcpy(s_saved_card, s_card.data, sizeof s_saved_card);
        s_card.status = CARD_READY;
    }
    else memcpy(s_card.data, s_saved_card, sizeof s_saved_card);
}

void gc_state_exi(GcState *s)
{
    GC_FIELD(s_ipl); GC_FIELD(s_card.position); GC_FIELD(s_card.address); GC_FIELD(s_card.programmed);
    GC_FIELD(s_card.command); GC_FIELD(s_card.status); GC_FIELD(s_card.interrupt_enabled);
    GC_FIELD(s_card.interrupt_pending);
}

int gc_exi_writing(void)
{
    return (gc_reg(EXI_BASE, 4) & EXI_SELECT) == EXI_SLOT_A &&
           (s_card.command == CARD_PROGRAM || s_card.command == CARD_ERASE_SECTOR || s_card.command == CARD_ERASE_ALL);
}
