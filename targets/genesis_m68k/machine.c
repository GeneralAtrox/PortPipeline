/* Compile the shared instruction helpers without Saturn's sound scheduler or bus. */
#include "gen_cpu.h"
#include <stdio.h>
#include <string.h>
#define port_log(...) ((void)0)
#include "../../port/saturn/sat_m68k.c"
#define exception gen_exception
#include "../../port/saturn/sat_m68k_g0.c"
#include "../../port/saturn/sat_m68k_g4.c"
/* Capture the actual operand once, including indirect device reads.
   Replace the shared core's flat MUL/DIV extras locally. */
static u32 timed_operand(const Ea *e, int sz, u32 op)
{
    u32 src = ea_get(e, sz);
    if ((op & 0xf0c0) == 0xc0c0) m68k.cyc += mul_clocks(op, src) - 50;
    if ((op & 0xf0c0) == 0x80c0 && src)
        m68k.cyc += div_clocks(op, m68k.d[op >> 9 & 7], src) - 120;
    return src;
}
#define ea_get(e, sz) timed_operand(e, sz, op)
#include "../../port/saturn/sat_m68k_g8.c"
#undef ea_get
#undef exception

static void interpret(u32 op)
{
    if (!(m68k.sr & SR_S) && privileged_op(op)) {
        m68k.pc -= 2;
        gen_exception(8);
        return;
    }
    if (op == 0x4afc) {
        m68k.pc -= 2;
        gen_exception(4);
        return;
    }
    m68k.cyc += m68k_extra_clocks(op) + condition_clocks(op);
    if (op >> 12 == 10 || op >> 12 == 15) m68k.cyc -= 24;
    m68k_exec(op);
}

u8 sat_sound_ram_bytes[0x80000];
u8 rom[0x800000], ram[65536], zram[8192], vram[65536], cram[128], vsram[128];
u8 regs[32];
static u8 io[32];
u8 visited[0x200000];
static u32 length, address, mode, pending, address_hi, frame, line, bus;
u32 native, steps, gen_event_cyc, gen_fast_rom_end;
static FILE *trace;
enum { LINE_CYCLES = 488 };
static u32 line_start, line_cycles = LINE_CYCLES;
static unsigned virq, vint_due;

static u32 misses[65536], ram_steps;
static int neutral, no_start;
static u32 fill;
#include <errno.h>
#ifdef GEN_HOST
#include "gen_host.h"
#include "gen_hook.h"
#endif
#include "save.h"
#include "cartridge.h"
#include "video.h"
#ifdef GEN_CAUSAL
#include "causal.h"
#endif
#ifdef GEN_AUDIO
#include "playback.h"
#endif

#include "timing.h"

#include "bus.h"

void gen_record(u32 pc)
{
    visited[pc/2] = 1;
    fwrite(&pc, 4, 1, trace);
}

#include <generated.inc>
#include "ram_jump.h"
#ifdef GEN_HOST
#include "gen_state.h"
#endif

__declspec(dllexport) void probe(M68k *state)
{
    m68k = *state;
    translated();
    *state = m68k;
}

static int probe_step(M68k *state, u8 *image, int fallback)
{
    length = 65536;
    memcpy(rom, image, length);
    memcpy(ram, image, sizeof ram);
    m68k = *state;
    int hit = 1;
    if (fallback) interpret(m_fetch());
    else hit = translated();
    memcpy(image, ram, sizeof ram);
    *state = m68k;
    return hit;
}

__declspec(dllexport) int probe_memory(M68k *state, u8 *image)
{
    return probe_step(state, image, 0);
}

__declspec(dllexport) int probe_fallback(M68k *state, u8 *image)
{
    return probe_step(state, image, 1);
}

#ifdef GEN_HOST
int genesis_run(int argc, char **argv)
#else
int main(int argc, char **argv)
#endif
{
#ifdef PLAY
    if (argc != 2) return 2;
#else
    if (argc != 5) return 2;
    no_start = getenv("GENESIS_NO_START") != NULL;
    neutral = getenv("GENESIS_NEUTRAL") != NULL;
#endif
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 3;
    length = (u32)fread(rom, 1, sizeof rom, f);
    if (fgetc(f) != EOF || ferror(f)) { fclose(f); return 4; }
    fclose(f);
#ifdef PLAY
    trace = fopen("NUL", "wb");
    io[1] = REGION;
#else
    trace = fopen(argv[2], "wb");
    if (!trace) return 4;
    io[1] = (u8)atoi(argv[3]);
#endif
    if (!trace || length < 512) return 4;
    {
        u32 hash = 2166136261u;
        for (u32 i=0; i<length; i++) hash = (hash ^ rom[i])*16777619u;
#if EXPECTED
        if (hash != EXPECTED) return 7;
#endif
#ifdef GEN_HOST
        gen_hook_cart(hash, length);
#endif
        map_cartridge();
        if (!open_save(hash)) return 8;
        update_rom_limit();
    }
#ifdef GEN_HOST
    if (!genesis_open(ram)) return 9;
#elif defined(PLAY)
    if (!open_window()) return 9;
#endif
#ifdef GEN_AUDIO
    board = gen_audio_create(rom, length, ram, io[1]&64, pcm, NULL);
    if (!board) return 10;
    atexit(close_audio);
#ifdef GEN_HOST
    save_state_provider(&gen_provider);
#endif
#if defined(PLAY) && !defined(GEN_HOST)
    open_device();
#endif
#endif
    m68k_reset();
#ifdef PLAY
    u32 frames = 0xffffffffu;
#else
    u32 frames = (u32)atoi(argv[4]);
#endif
    line_start = m68k.cyc;
#ifdef GEN_CAUSAL
    probe_open();
#endif
    for (frame = 0; frame < frames; frame++) {
#ifdef GEN_CAUSAL
        probe_begin();
#endif
#ifdef GEN_HOST
        gen_audio_mute(board, genesis_begin());
        unsigned field_w = (regs[12] & 7) == 1 ? gen_wide.width : 0;
        gen_border_side = gen_border && (regs[12] & 7) == 1 ?
                          gen_border(genesis_render() ? borders : NULL, vsram) : 0;
        if (gen_border_side) field_w = 320 + 2*gen_border_side;
        else if (field_w > 320 && gen_wide_prepare) gen_wide_prepare(vsram);
#endif
        active_lines = display_height();
        unsigned next_res = (regs[12] & 6) == 6;
        if (next_res != double_res) memset(pixels, 0, sizeof pixels);
        double_res = next_res;
        for (line = 0; line < total_lines(); line++) {
            advance_line();
            while ((s32)(m68k.cyc - line_start) < (s32)line_cycles) {
                update_vint();
                service_interrupt();
                if (m68k.cyc - line_start >= line_cycles) break;
                if (m68k.stopped) {
                    if (!vint_due) { m68k.cyc = line_start + line_cycles; break; }
                    m68k.cyc = line_start + vint_due;
                    continue;
                }
                u32 pc = m68k.pc & 0xffffff;
                if ((pc & 1) || (pc >= length && pc < 0xe00000 && !cart_work(pc))) {
                    fprintf(stderr, "invalid PC %x frame %u\n", pc, frame);
                    return 5;
                }
#ifdef GEN_HOST
                if (gen_hook_count && pc < length && gen_pc_hooked[pc >> 1] && gen_hook_enter(pc)) continue;
#endif
                if (pc < length && !visited[pc/2]) gen_record(pc);
                steps++;
#ifdef GEN_CAUSAL
                probe_visit(pc);
#endif
                int fixed = pc < length && !mapped_code(pc);
                if (fixed ? translated() : pc >= 0xe00000 && ram_jump(pc)) native++;
                else {
                    u32 op = m_fetch();
                    if (pc >= length) ram_steps++;
                    else misses[op]++;
                    interpret(op);
                }
            }
            update_vint();
#ifdef GEN_AUDIO
            audio_until(3420);
#endif
            line_start += line_cycles;
        }
        if (!flush_save()) return 9;
#ifdef GEN_CAUSAL
        probe_end();
#endif
#ifdef GEN_HOST
        GenAudioStats sound = gen_audio_stats(board);
        genesis_trace(sound.irq_acks, sound.fm_writes, sound.dac_writes, sound.bank_reads);
        if (field_w > 320 && !gen_border_side && gen_view.cover && genesis_render()) {
            /* Keep the output shape fixed. Centre the visible interval as
               it closes, even at an asymmetric end of the map. */
            unsigned pillar = (field_w-320)*gen_view.cover/48;
            int shift = gen_wide.shift_a;
            if (shift < 0) shift = 0;
            if (shift > (int)field_w-320) shift = (int)field_w-320;
            unsigned start = shift*gen_view.cover/24;
            if (start > 2*pillar) start = 2*pillar;
            for (unsigned y = 0; y < output_height(); ++y) {
                u32 *row = wide_pixels[y];
                memmove(row + pillar, row + start, (field_w-2*pillar)*sizeof *row);
                memset(row, 0, pillar*sizeof *row);
                memset(row+field_w-pillar, 0, pillar*sizeof *row);
            }
        }
        if (field_w > 320) genesis_frame(*wide_pixels, GEN_MAX_W, field_w, output_height(), frame+1);
        else genesis_frame(*pixels, 320, regs[12]&1 ? 320 : 256, output_height(), frame+1);
#elif defined(PLAY)
        if (!display()) break;
#else
        if (frame % 60 == 59) {
            u32 hash = 0;
            for (int i=0; i<65536; i++) hash = hash*33 + vram[i];
            printf("%u pc=%x sr=%x display=%u vram=%08x steps=%u native=%u\n",
                   frame+1, m68k.pc, m68k.sr, !!(regs[1]&64), hash, steps, native);
            char name[512];
            snprintf(name, sizeof name, "%s.%u", argv[2], frame+1);
            f = fopen(name, "wb");
            if (!f) return 6;
            fwrite(vram, 1, sizeof vram, f);
            fwrite(cram, 1, sizeof cram, f);
            fwrite(regs, 1, sizeof regs, f);
            fwrite(pixels, sizeof pixels[0], output_height(), f);
            fclose(f);
        }
#endif
    }
    if (native) {
        printf("RAM steps=%u\n", ram_steps);
        for (unsigned op=0; op<65536; op++)
            if (misses[op]) printf("ROM fallback %04x=%u\n", op, misses[op]);
    }
    fclose(trace);
#ifdef GEN_CAUSAL
    probe_close();
#endif
#ifdef GEN_AUDIO
    GenAudioStats stats = gen_audio_stats(board);
    printf("pcm pairs=%llu energy=%llu changes=%llu hash=%08x fm=%llu dac=%llu psg=%llu\n",
           pairs, energy, changes, pcm_hash, stats.fm_writes, stats.dac_writes, stats.psg_writes);
#ifndef PLAY
    u64 expected = (u64)frames * (io[1]&64 ? 313 : 262) * 3420 * 48000 /
                   (io[1]&64 ? 53203424 : 53693175);
    if (pairs != expected || pairs != stats.samples) return 11;
    if (getenv("GENESIS_CHECK_PCM") && (!energy || !changes)) return 12;
#endif
#endif
    return 0;
}
