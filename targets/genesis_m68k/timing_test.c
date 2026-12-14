/* Nearest existing: differential.py checks single CPU instructions.
   Exercise device deadlines without requiring a cartridge or audio backend.
   Compile in a private directory with an interpreter-only generated.inc. */
#include <assert.h>
#define main genesis_main
#include "machine.c"
#undef main

static void counters(void)
{
    io[1] = 192;
    active_lines = 224;
    regs[1] = 64;
    for (line = 0; line < 313; ++line) {
        unsigned expected = line < 259 ? line & 255 : line - 57;
        assert((hv_counter() >> 8) == expected);
    }
    line = 281;
    assert(hv_counter() >> 8 == 224);
    active_lines = 240;
    line = 267;
    assert(hv_counter() >> 8 == 0xd2);
    io[1] = 128;
    active_lines = 224;
    line = 235;
    assert(hv_counter() >> 8 == 0xe5);
    line = 0;
    assert((hv_counter() & 255) == 133);
    m68k.cyc = 43;
    assert((hv_counter() & 255) == 233);
    regs[12] = 1;
    m68k.cyc = 42;
    assert((hv_counter() & 255) == 229);
    m68k.cyc = 112;
    assert((hv_counter() & 255) == 0);
}

static void fifo(void)
{
    regs[12] = 0;
    m68k.cyc = 0;
    mode = 1;
    for (int i = 0; i < 4; i++) vdp_fifo_push();
    assert(m68k.cyc == 0 && fifo_status() == 0x100 && fifo_next == 0);
    assert(fifo_due[0] == 510 && fifo_due[3] == 1770);
    vdp_fifo_push();
    assert(m68k.cyc == 73 && fifo_next == 1);
    mode = 2;
    vdp_fifo_push();
    assert(fifo_next == 1);
    pending = 1;
    sat_snd_rd(0xc00008, 2);
    assert(pending);
    sat_snd_rd(0xc00004, 2);
    assert(!pending);
    sat_snd_rd(0xc00000, 2);
    assert(fifo_status() == 0x200);
}

static void dma_wrap(void)
{
    m68k.cyc = 0;
    line = 261;
    mode = 1;
    regs[15] = 2;
    address = 0;
    ram[0] = 0x12;
    ram[1] = 0x34;
    dma_transfer(0xe00000, 95);
    assert(m68k.cyc == 488 && dma_words == 12 && half_word == 1 && address == 166);
    assert(vram[0] == 0x12 && vram[1] == 0x34);
    line_start += line_cycles;
    line = 0;
    advance_line();
    assert(dma_words == 4 && half_word == 1 && m68k.cyc == line_start + line_cycles);
    line_start += line_cycles;
    line++;
    advance_line();
    assert(!dma_words && !half_word && address == 190 && m68k.cyc < gen_event_cyc);
}

static void interrupt_ack(void)
{
    line = active_lines;
    line_start = m68k.cyc;
    advance_line();
    assert(gen_event_cyc == line_start + 109);
    m68k.cyc = gen_event_cyc;
    update_vint();
    assert(virq && gen_event_cyc == line_start + line_cycles);
    for (unsigned p = 0; p < 10; ++p) {
        m68k.cyc = p;
        virq = 1;
        regs[1] = 32;
        m68k.sr = SR_S;
        m68k.a[7] = 0xff8000;
        service_interrupt();
        assert(m68k.cyc - p >= 49 && m68k.cyc - p <= 58 && m68k.cyc % 10 == 9);
    }
}

static void interlace(void)
{
    memset(regs, 0, sizeof regs);
    memset(vram, 0, sizeof vram);
    memset(cram, 0, sizeof cram);
    regs[1] = 64;
    regs[2] = 48;
    regs[4] = 7;
    regs[5] = 124;
    regs[12] = 7;
    regs[13] = 60;
    double_res = 1;
    frame = 0;
    active_lines = 224;
    assert(output_height() == 448);
    vram[0xc001] = 1;
    vram[64] = 0x10;
    vram[68] = 0x20;
    vram[127] = 0x03;
    cram[3] = 2;
    cram[5] = 4;
    cram[7] = 6;
    draw_line(0);
    assert(pixels[0][0] == palette[1]);
    frame = 1;
    draw_line(0);
    assert(pixels[1][0] == palette[2] && pixels[0][0] == palette[1]);
    assert((sat_snd_rd(0xc00004, 2) & 16) != 0);
    frame = 2;
    assert((sat_snd_rd(0xc00004, 2) & 16) == 0);
    vram[0xc000] = 0x1c; /* Both flips plus the discarded pattern bit. */
    draw_line(0);
    assert(pixels[0][0] == palette[3]);
    assert(viewport_row(223) == 446);
    frame = 3;
    assert(viewport_row(223) == 447);
    active_lines = 240;
    assert(viewport_row(7) >= output_height() && viewport_row(8) == 1);
    assert(viewport_row(231) == 447 && viewport_row(232) >= output_height());
    double_res = 0;
    assert(output_height() == 224);
}

int main(void)
{
    counters();
    fifo();
    dma_wrap();
    interrupt_ack();
    m68k.cyc = 0;
    sat_snd_wr(0xa00001, 1, 0);
    sat_snd_rd(0xa00000, 2);
    assert(m68k.cyc == 2);
    interlace();
    puts("PASS Mode 5, interlace 2, FIFO, latch, DMA wrap, VINT, E clock and Z80");
}
