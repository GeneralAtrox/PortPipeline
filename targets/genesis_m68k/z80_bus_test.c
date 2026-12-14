/* Nearest existing: timing_test.c checks the VDP without the sound board.
   Compile with GEN_AUDIO and an interpreter-only generated.inc. */
#include <assert.h>
#define main genesis_main
#include "machine.c"
#undef main

static void setup(void)
{
    if (board) gen_audio_destroy(board);
    length = sizeof rom;
    board = gen_audio_create(rom, length, ram, 1, NULL, NULL);
    assert(board);
    gen_audio_write(board, 0xa11200, 1);
    line = line_start = m68k.cyc = audio_clocks = audio_edge = 0;
    active_lines = 224;
    io[1] = 192;
    regs[12] = 1;
    advance_line();
}

static void request(unsigned cycle, unsigned held)
{
    m68k.cyc = line_start + cycle;
    sat_snd_wr(0xa11100, 2, held << 8);
    assert((sat_snd_rd(0xa11100, 1) & 1) == (held ^ 1u));
}

static void holds(void)
{
    setup();
    request(60, 1);
    request(210, 0);
    audio_until(3420);
    assert(gen_audio_stats(board).z80_ticks == 228 - 70);
    setup();
    request(390, 1);
    audio_until(3420);
    line_start += line_cycles;
    advance_line();
    request(120, 0);
    audio_until(3420);
    assert(gen_audio_stats(board).z80_ticks == 390 * 7 / 15 + 228 - 120 * 7 / 15);
    /* The floating byte is the even instruction-stream byte, not busy. */
    m68k.pc = 10;
    rom[10] = 0x6b;
    assert(sat_snd_rd(0xa04000, 1) == 0x6b);
}

static void interrupt(unsigned wide)
{
    setup();
    regs[12] = (u8)wide;
    line = 224;
    advance_line();
    request(10, 1);
    unsigned edge = (wide ? 112u : 109u) * 7;
    audio_until(edge-1);
    assert(!gen_audio_irq_ticks(board));
    audio_until(edge);
    assert(gen_audio_irq_ticks(board) == 228);
    audio_until(3420);
    ++line;
    advance_line();
    audio_until(edge - 15);
    assert(gen_audio_irq_ticks(board) == 1);
    audio_until(edge);
    assert(!gen_audio_irq_ticks(board));
    assert(!gen_audio_stats(board).irq_acks);
}

static void bank_read(void)
{
    setup();
    request(0, 1);
    /* LD A,($8000) followed by HALT reads one bank byte. */
    u8 code[] = {0x3a, 0x00, 0x80, 0x76};
    for (unsigned i=0; i<sizeof code; ++i) gen_audio_write(board, 0xa00000+i, code[i]);
    request(0, 0);
    audio_until(3420);
    GenAudioStats stats = gen_audio_stats(board);
    assert(stats.bank_reads == 1 && stats.bank_waits == 3);
    assert(stats.z80_ticks == 225 && m68k.cyc == 1);
}

static void ym(u8 reg, u8 data)
{
    gen_audio_write(board, 0xa04000, reg);
    gen_audio_write(board, 0xa04001, data);
}

static void timers(int mute)
{
    setup();
    gen_audio_mute(board, mute);
    request(0, 1);
    ym(0x24, 255);
    ym(0x25, 3);
    ym(0x26, 255);
    ym(0x27, 15);
    assert(gen_audio_read(board, 0xa04000) == 128);
    gen_audio_advance(board, 1005);
    assert(gen_audio_read(board, 0xa04000) == 128);
    gen_audio_advance(board, 15);
    assert(gen_audio_read(board, 0xa04000) == 129);
    gen_audio_advance(board, 330);
    assert(gen_audio_read(board, 0xa04000) == 1);
    gen_audio_advance(board, 16125-1350);
    assert(gen_audio_read(board, 0xa04000) == 1);
    gen_audio_advance(board, 15);
    assert(gen_audio_read(board, 0xa04000) == 3);
}

int main(void)
{
    holds();
    interrupt(0);
    interrupt(1);
    bank_read();
    timers(0);
    timers(1);
    gen_audio_destroy(board);
    puts("PASS intra-line / straddle / VINT H32+H40 / bank waits / timers and busy normal+muted");
    return 0;
}
