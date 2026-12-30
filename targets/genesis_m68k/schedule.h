/* The field, line and instruction loop. All of its state is static, so native C can run the guest from inside a routine
 * (native_nest.h) through the same loop: scanlines, interrupts, sound and presented fields go on as ever.
 *
 * Nearest existing: timing.h - what one line, interrupt or transfer costs, never the order they come in. */
enum { RUN_ON = -1, RUN_RETURNED = -2, RUN_LEFT = -3, RUN_RESTORED = -4 }; /* 0 and up are the program's exit codes */
static u32 frame_limit;
#ifdef GEN_HOST
static unsigned field_w;
#endif
#ifndef PLAY
static const char *capture_name;
#endif

static void field_begin(void)
{
#ifdef GEN_AUDIO
    /* Reconstruct the exact clock remainder after a frame-boundary load. */
    audio_carry = (unsigned)((u64)frame * total_lines() * 3420 * gen_native_hz() % gen_sim_hz());
#endif
#ifdef GEN_CAUSAL
    probe_begin();
#endif
#ifdef GEN_HOST
    gen_audio_mute(board, genesis_begin());
    field_w = (regs[12] & 7) == 1 ? gen_wide.width : 0;
    gen_border_side = gen_border && (regs[12] & 7) == 1 ?
                      gen_border(genesis_render() ? borders : NULL, vsram) : 0;
    if (gen_border_side) field_w = 320 + 2*gen_border_side;
    else if (field_w > 320 && gen_wide_prepare) gen_wide_prepare(vsram);
#endif
    active_lines = display_height();
    unsigned next_res = (regs[12] & 6) == 6;
    if (next_res != double_res) memset(pixels, 0, sizeof pixels);
    double_res = next_res;
#ifdef GEN_HOST
#endif
    line = 0;
    advance_line();
}

/* The field is complete: save, show, count. RUN_ON, or how the program ends. */
static int field_end(void)
{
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
    if (!display()) return 0;
#else
    if (frame % 60 == 59) {
        u32 hash = 0;
        for (int i=0; i<65536; i++) hash = hash*33 + vram[i];
        printf("%u pc=%x sr=%x display=%u vram=%08x steps=%u native=%u\n",
               frame+1, m68k.pc, m68k.sr, !!(regs[1]&64), hash, steps, native);
        char name[512];
        snprintf(name, sizeof name, "%s.%u", capture_name, frame+1);
        FILE *f = fopen(name, "wb");
        if (!f) return 6;
        fwrite(vram, 1, sizeof vram, f);
        fwrite(cram, 1, sizeof cram, f);
        fwrite(regs, 1, sizeof regs, f);
        fwrite(pixels, sizeof pixels[0], output_height(), f);
        fclose(f);
    }
#endif
    return ++frame < frame_limit ? RUN_ON : 0;
}

/* Run the guest. With a return address, only until the machine stands there again with its stack at sp: RUN_RETURNED,
   the interrupts of that instruction already taken. RUN_LEFT: the guest dropped that stack level for good. */
#ifdef GEN_NATIVE_C
static void hurry_instruction(u32 began);
#endif
static int schedule(u32 ret, u32 sp)
{
#ifdef GEN_NATIVE_C
    if (native_settled()) goto settled;
#else
    (void)ret; (void)sp;
#endif
    for (;;) {
        while ((s32)(m68k.cyc - line_start) < (s32)line_cycles) {
            update_vint();
            service_interrupt();
            if (m68k.cyc - line_start >= line_cycles) break;
            if (m68k.stopped) {
                if (!vint_due) { m68k.cyc = line_start + line_cycles; break; }
                m68k.cyc = line_start + vint_due;
                continue;
            }
#ifdef GEN_NATIVE_C
        settled:
            if (ret && (s32)(m68k.a[7] - sp) >= 0) {
                int there = m68k.a[7] == sp && (m68k.pc & 0xffffff) == ret;
                if (there || m68k.a[7] != sp) {
                    native_settle();
                    return there ? RUN_RETURNED : RUN_LEFT;
                }
            }
#endif
            u32 pc = m68k.pc & 0xffffff;
            if ((pc & 1) || (pc >= length && pc < 0xe00000 && !cart_work(pc))) {
                fprintf(stderr, "invalid PC %x frame %u\n", pc, frame);
                return 5;
            }
#if defined(GEN_HOST) && !defined(GEN_NO_HOOKS)
            if (gen_hook_count && pc < length && gen_pc_hooked[pc >> 1] && gen_hook_enter(pc)) continue;
#endif
            if (pc < length && !visited[pc/2]) gen_record(pc);
            steps++;
#ifdef GEN_CAUSAL
            probe_visit(pc);
#endif
#ifdef GEN_NATIVE_C
            u32 began = m68k.cyc;
            native_took = 0;
#endif
            int fixed = pc < length && !mapped_code(pc);
            if (fixed ? translated() : pc >= 0xe00000 && ram_jump(pc)) native++;
            else {
                u32 op = m_fetch();
                if (pc >= length) ram_steps++;
                else misses[op]++;
                interpret(op);
#ifdef GEN_NATIVE_C
                if (native_active) native_leave();
#endif
            }
#ifdef GEN_NATIVE_C
            if (native_hurry && !native_took) hurry_instruction(began);
#endif
        }
        update_vint();
#ifdef GEN_AUDIO
        audio_until(3420);
#endif
        line_start += line_cycles;
        if (++line < total_lines()) {
            advance_line();
            continue;
        }
        int end = field_end();
        if (end != RUN_ON) return end;
#ifdef GEN_NATIVE_C
        if (native_rewound()) return RUN_RESTORED;
#endif
        field_begin();
    }
}

#ifdef GEN_NATIVE_C
#include "native_nest.h"
#include "native_piece.h"
#else
static int run_fields(void)
{
    field_begin();
    return schedule(0, 0);
}
#endif
