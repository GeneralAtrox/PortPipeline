/* Compile the shared instruction helpers without Saturn's sound scheduler or bus. */
#include "gen_cpu.h"
#include <stdio.h>
#include <string.h>
/* Keep the shared core's recorder arguments type-checked but unevaluated. */
#define port_log(...) ((void)(0 ? printf(__VA_ARGS__) : 0))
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
#define M68K_EXTERNAL_EOR_TIMING
#include "../../port/saturn/sat_m68k_g8.c"
#undef M68K_EXTERNAL_EOR_TIMING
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
static u32 length, address, mode, pending, address_hi, frame, line;
#ifndef GEN_AUDIO
static u32 bus;
#endif
u32 native, steps, gen_event_cyc, gen_fast_rom_end;
static FILE *trace;
enum { LINE_CYCLES = 488 };
static u32 line_start, line_cycles = LINE_CYCLES;
static unsigned virq, vint_due;

static u32 misses[65536], ram_steps;
#ifndef PLAY
static int neutral, no_start;
#endif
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

#include "gen_rate.h"
static unsigned selected_hz;
void gen_set_sim_hz(unsigned hz) { selected_hz = hz; }
unsigned gen_native_hz(void) { return io[1] & 64 ? 50u : 60u; }
unsigned gen_sim_hz(void) { return selected_hz ? selected_hz : gen_native_hz(); }
unsigned gen_sim_subtick(void) { return port_sim_subtick(frame, gen_native_hz(), gen_sim_hz()); }
int32_t gen_sim_q16_frac(void)
{
    int32_t carry = (int32_t)((u64)frame * 65536 * gen_native_hz() % gen_sim_hz());
    return gen_sim_q16_step(65536, &carry);
}

#include "timing.h"

#include "bus.h"

void gen_record(u32 pc)
{
    visited[pc/2] = 1;
    fwrite(&pc, 4, 1, trace);
}

#include <generated.inc>
#include "ram_jump.h"
#ifdef GEN_NATIVE_C
#include "native_c.h"
#endif
#ifdef GEN_HOST
#include "gen_state.h"
#endif

#include "schedule.h"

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
    frame_limit = 0xffffffffu;
#else
    frame_limit = (u32)atoi(argv[4]);
#endif
    line_start = m68k.cyc;
#ifdef GEN_NATIVE_C
    native_start();
#endif
#ifdef GEN_CAUSAL
    probe_open();
#endif
#ifndef PLAY
    capture_name = argv[2];
#endif
    if (frame_limit) {
        int end = run_fields();
        if (end) return end;
    }
    if (native) {
        printf("RAM steps=%u\n", ram_steps);
        for (unsigned op=0; op<65536; op++)
            if (misses[op]) printf("ROM fallback %04x=%u\n", op, misses[op]);
    }
    fclose(trace);
#if defined(GEN_NATIVE_C) && !defined(GEN_HOST)
    gen_native_report();
#endif
#ifdef GEN_CAUSAL
    probe_close();
#endif
#ifdef GEN_AUDIO
    GenAudioStats stats = gen_audio_stats(board);
    printf("pcm pairs=%llu energy=%llu changes=%llu hash=%08x fm=%llu dac=%llu psg=%llu\n",
           pairs, energy, changes, pcm_hash, stats.fm_writes, stats.dac_writes, stats.psg_writes);
#ifndef PLAY
    u64 audio_total = (u64)frame_limit * total_lines() * 3420 * gen_native_hz() / gen_sim_hz();
    /* The board emits PCM on complete 15-master-clock Z80 ticks. */
    u64 expected = (audio_total / 15 * 15) * 48000 / (io[1]&64 ? 53203424 : 53693175);
    if (pairs != expected || pairs != stats.samples) return 11;
    if (getenv("GENESIS_CHECK_PCM") && (!energy || !changes)) return 12;
#endif
#endif
    return 0;
}
