/* Sega bank registers map seven 512 KiB windows above a fixed first
   bank. Preserve the original bytes separately so the sound CPU and
   VDP see the same live ROM window as the 68000. */
static u8 backing[0x800000], cart_ram[65536];
static u32 bank_mask, work_base;

static void map_cartridge(void)
{
    if (length > 0x400000) {
        memcpy(backing, rom, length);
        memset(backing + length, 255, sizeof backing - length);
        bank_mask = sizeof backing / 0x80000 - 1;
        length = 0x400000;
    }
    /* Expansion cartridges with a reset stack in their private RAM
       page need writable memory before their first subroutine call. */
    u32 page = header_long(0) & 0xff0000;
    if (length <= 0x20000 && (page == 0x420000 || page == 0x600000))
        work_base = page;
}

static int cart_work(u32 a)
{
    return work_base && (a & 0xff0000) == work_base;
}

/* Never dispatch a PC-only translation through a changed mapping.
   Include extension words that might cross the fixed bank boundary. */
static int mapped_code(u32 pc)
{
    if (bank_mask && pc + 10 > 0x80000) return 1;
    return (save_control & 1) && pc <= last && pc + 10 > (first & ~1u);
}

static u8 cart_read(u32 a)
{
    if ((save_control & 1) && a >= (first & ~1u) && a <= last) {
        if (!(a & 1)) return 255;
        if (serial_save) return (u8)(serial_read() & (split_serial ? 1 : 255));
        return save_ram[(a-first)/2];
    }
    if (a < length) return rom[a];
    if (cart_work(a)) return cart_ram[a & 65535];
    return 255;
}

static void cart_write(u32 a, u8 value)
{
    if (a == 0xa130f1 && first < length && !serial_save && count) {
        save_control = value & 3;
    } else if (bank_mask && a >= 0xa130f3 && a <= 0xa130ff && (a & 1)) {
        unsigned window = (a >> 1) & 7;
        memcpy(rom + window * 0x80000, backing + (value & bank_mask) * 0x80000, 0x80000);
    } else if (split_serial && a == first-1) {
        serial_write((ee.pins & 1) | ((value & 1) << 1));
    } else if (save_control == 1 && (a & 1) && a >= first && a <= last) {
        if (serial_save) {
            serial_write(split_serial ? (ee.pins & 2) | (value & 1) : value);
        } else {
            u8 *cell = &save_ram[(a-first)/2];
            SAVE_BYTE("genesis", "sram", (a-first)/2, *cell, value, m68k.pc);
            if (*cell != value) dirty = 1;
            *cell = value;
        }
    } else if (cart_work(a)) cart_ram[a & 65535] = value;
}
