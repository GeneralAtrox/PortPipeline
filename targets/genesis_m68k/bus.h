/* Nearest existing: machine.c. Cartridge, I/O and VDP ports in bus order. */
static void update_rom_limit(void)
{
    gen_fast_rom_end = bank_mask ? 0x80000 : length;
    if ((save_control & 1) && first < gen_fast_rom_end) gen_fast_rom_end = first & ~1u;
}

static void data_word(u32 v)
{
    pending = 0;
    u8 *mem = mode == 3 ? cram : mode == 5 ? vsram : vram;
    u32 a = address & (mem == vram ? 65535 : 127);
    if ((mode & 3) != 2) {
        mem[a] = (u8)(v >> 8);
        mem[a ^ 1] = (u8)v;
    }
    address = (address + regs[15]) & 65535;
    while (fill) {
        vram[address ^ 1] = (u8)(v >> 8);
        address = (address + regs[15]) & 65535;
        fill--;
    }
}

static void vdp_control(u32 v)
{
    if (!pending) {
        /* The first word takes effect immediately. A data access can
           cancel the second word and use the previous upper address
           latch, even after data auto-increment crossed a 16 KiB page. */
        address = address_hi | (v & 16383);
        mode = (mode & 12) | (v >> 14);
        if ((v & 0xc000) == 0x8000) {
            unsigned reg = (v >> 8) & 31, changed = regs[reg] ^ v;
            if (!reg && (changed & v & 16)) hint_enabled = 1;
            regs[reg] = (u8)v;
            if (reg == 1 && (changed & 64) && line < active_lines && early_write()) draw_line(line);
        } else pending = 1;
    } else {
        pending = 0;
        address_hi = (v & 3) << 14;
        address = (address & 16383) | address_hi;
        mode = (mode & 3) | ((v >> 2) & 12);
        if ((v & 128) && (regs[1] & 16)) {
            u32 src = (regs[21] | regs[22]<<8 | regs[23]<<16) * 2;
            u32 n = regs[19] | regs[20]<<8;
            if (!n) n = 65536;
            drain_fifo();
            if ((regs[23] & 192) == 128) {
                fill = n;
                return;
            }
            if (regs[23] >= 192) {
                src >>= 1;
                while (n--) {
                    vram[address ^ 1] = vram[(src++ & 65535) ^ 1];
                    address = (address + regs[15]) & 65535;
                }
            } else {
                dma_transfer(src, n);
            }
            regs[19] = regs[20] = 0;
        }
    }
}

/* BUSACK drives only D8. As in Genesis Plus GX ctrl_io_read_word,
   sample the instruction stream at the current extension-fetch PC for
   floating bits. Never recurse through I/O or charge another bus cycle. */
static u8 open_bus_byte(u32 a)
{
    u32 pc = (m68k.pc & 0xfffffe) | (a & 1);
    return pc < length ? rom[pc] : pc >= 0xe00000 ? ram[pc & 65535] : 255;
}

static u8 busack_read(u32 a)
{
    u8 data = open_bus_byte(a);
    if (a & 1) return data;
#ifdef GEN_AUDIO
    audio_sync();
    return (data & 0xfe) | (gen_audio_read(board, 0xa11100) & 1);
#else
    return (data & 0xfe) | !bus;
#endif
}

static u32 bus_read(u32 a, int size)
{
    a &= 0xffffff;
    if (size == 4) {
        u32 hi = sat_snd_rd(a, 2);
        return hi << 16 | sat_snd_rd(a+2, 2);
    }
    if ((a & 0xffffe0) == 0xc00000) {
#ifdef GEN_AUDIO
        if ((a & 0xfffff8) == 0xc00010) audio_sync();
#endif
        update_vint();
        if ((a & 12) == 4) pending = 0;
        u32 v = (a & 12) == 4 ? 0x3400 | (field_bit() << 4) | (virq << 7) | fifo_status() | hblank_status() | (line >= active_lines ? 8 : 0) | ((io[1]>>6)&1)
                : (a & 12) == 8 ? hv_counter() : 0;
        if (!(a & 12)) {
            pending = 0;
            drain_fifo();
            u8 *mem = mode == 8 ? cram : mode == 4 ? vsram : vram;
            u32 i = address & (mem == vram ? 65534 : 126);
            v = mem[i]*256u + mem[i+1];
            address = (address + regs[15]) & 65535;
        }
        return size == 2 ? v : (a & 1 ? v & 255 : v >> 8);
    }
    if (size == 2) {
        u32 hi = bus_read(a, 1);
        return hi<<8 | bus_read(a+1, 1);
    }
    if (a < 0x800000) return cart_read(a);
    if (a >= 0xe00000) return ram[a & 65535];
    if ((a & ~1u) == 0xa11100) return busack_read(a);
#ifdef GEN_AUDIO
    if (sound_address(a)) {
        audio_sync();
        /* Without BUSACK the sound board does not drive the data lines
           (BlastEm genesis.c). An interrupt may have released BUSREQ. */
        if ((a >> 16) == 0xa0 && gen_audio_read(board, 0xa11100)) return open_bus_byte(a);
        return gen_audio_read(board, a);
    }
#else
    if (a >= 0xa00000 && a < 0xa04000) return zram[a & 8191];
#endif
    /* The unassigned three-button pad still responds to TH selection. */
    if (a == 0xa10005) return io[5]&64 ? 127 : 51;
    if (a == 0xa10003) {
#ifdef GEN_CAUSAL
        return io[3]&64 ? 127 ^ (probe_pad&63)
                        : 51 ^ ((probe_pad&3) | ((probe_pad>>2)&48));
#elif defined(GEN_HOST)
        return genesis_pad(io[3] & 64);
#elif defined(PLAY)
        int dirs = keys[VK_UP] | keys[VK_DOWN]<<1 | keys[VK_LEFT]<<2 | keys[VK_RIGHT]<<3;
        return io[3]&64 ? 127 ^ (dirs | keys['X']<<4 | keys['C']<<5)
                        : 51 ^ ((dirs&3) | keys['Z']<<4 | keys[VK_RETURN]<<5);
#else
        int start = !no_start && frame < (io[1]&64 ? 600u : 480u) && frame % 120 >= 60 && frame % 120 < 70;
        return io[3] & 64 ? (frame > 1800 && !neutral ? 0x77 : 0x7f) : (start ? 0x13 : 0x33);
#endif
    }
    /* Version bit 5 is high on a cartridge-only machine. Keep the
       configured region byte unchanged for save identity and timing. */
    if (a == 0xa10001) return io[1] | 0x20;
    if ((a & ~31u) == 0xa10000) return io[a & 31];
    return 255;
}

static void bus_write(u32 a, int size, u32 v)
{
    a &= 0xffffff;
    if (size == 4) {
        sat_snd_wr(a, 2, v >> 16);
        sat_snd_wr(a+2, 2, v & 65535);
#ifdef GEN_AUDIO
    } else if ((a & 0xfffff8) == 0xc00010) {
        audio_sync();
        if (size == 2 || (a&1)) gen_audio_write(board, a|1, (u8)v);
#endif
    } else if ((a & 0xffffe0) == 0xc00000) {
        if ((a & 12) == 4) vdp_control(v);
        else if (!(a & 12)) {
            vdp_fifo_push();
            unsigned index = (address >> 1) & 63;
            data_word(v);
            if (mode == 3 && line < active_lines && early_write()) recolor(line, index);
        }
    } else if (split_serial && size == 2 && a == first-1) {
        serial_write((v & 1) | ((v >> 7) & 2));
    } else if (size == 2) {
        bus_write(a, 1, v >> 8);
        bus_write(a+1, 1, v & 255);
    } else if (a < 0x800000 || (a & 0xfffff0) == 0xa130f0) {
        cart_write(a, (u8)v);
        update_rom_limit();
    } else if (a >= 0xe00000) ram[a & 65535] = (u8)v;
#ifdef GEN_AUDIO
    else if (sound_address(a)) {
        audio_sync();
        gen_audio_write(board, a, (u8)v);
    }
#else
    else if (a >= 0xa00000 && a < 0xa04000) zram[a & 8191] = (u8)v;
    else if (a == 0xa11100) bus = v & 1;
#endif
    else if (a > 0xa10001 && a < 0xa10020) io[a & 31] = (u8)v;
}

u32 sat_snd_rd(u32 a, int size)
{
    if (size != 4 && (a & 0xff0000) == 0xa00000) m68k.cyc++;
    return bus_read(a, size);
}

void sat_snd_wr(u32 a, int size, u32 v)
{
    if (size != 4 && (a & 0xff0000) == 0xa00000) m68k.cyc++;
#ifdef GEN_CAUSAL
    static int depth;
    if (!depth++) v = probe_write(a, size, v);
#endif
    bus_write(a, size, v);
#ifdef GEN_CAUSAL
    depth--;
#endif
}
