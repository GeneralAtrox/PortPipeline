#include "gen_native.h"

#define WAVE_HEIGHTS 0x0003B274u
#define PLAYER_ROUTINE 0xFFFFB005u
#define FOREGROUND_Y 0xFFFFEE84u
#define BACKGROUND_X 0xFFFFEE8Cu
#define BACKGROUND_DRIFT 0xFFFFEE8Eu
#define BACKGROUND_Y 0xFFFFEE90u
#define COLUMN_SCROLL 0xFFFFEEEAu
#define LEVEL_FRAME 0xFFFFFE04u

enum { X = 0x10, N = 8, Z = 4, V = 2, C = 1, CODES = 0x1F };
enum { PLAYER_DYING = 6, COLUMNS = 20, WAVE_MASK = 15 };

static void set_word(u32 *reg, u32 value)
{
    *reg = (*reg & 0xFFFF0000u) | (value & 0xFFFFu);
}

static void set_codes(u32 changed, u32 codes)
{
    m68k.sr = (u16)((m68k.sr & ~changed) | codes);
}

static u32 wave_height(u32 index)
{
    return (u32)(s32)(s8)gen_load(WAVE_HEIGHTS + index, 1);
}

static void leave_wave_still(u32 routine)
{
    u32 left = routine - PLAYER_DYING;
    u32 codes = left ? 0u : Z;
    if (left & 0x80u) codes |= N;
    if (routine & ~left & 0x80u) codes |= V;
    set_codes(N | Z | V | C, codes);
    gen_native_charge(42u);
}

static void drift_background(void)
{
    u32 drift = (gen_load(BACKGROUND_DRIFT, 2) + 6u) & 0xFFFFu;
    gen_store(BACKGROUND_DRIFT, 2, drift);
    set_word(&m68k.d[0], (drift & 0x60u) + 0x1000u);
    gen_store(BACKGROUND_X, 2, m68k.d[0]);
}

void AizWaveVsram(void)
{
    u32 step, line, scroll, codes, sum = 0u;
    u32 out = COLUMN_SCROLL;
    u32 routine = gen_load(PLAYER_ROUTINE, 1);
    if (routine >= PLAYER_DYING) {
        leave_wave_still(routine);
        return;
    }
    drift_background();
    gen_observe(0x03B196u);

    scroll = gen_load(FOREGROUND_Y, 2) << 16;
    line = gen_load(BACKGROUND_Y, 2);
    step = (u32)((s32)(s16)gen_load(LEVEL_FRAME, 2) >> 2);
    do {
        step = (step + 2u) & WAVE_MASK;
        sum = (wave_height(step) & 0xFFFFu) + line;
        set_word(&scroll, sum);
        gen_store(out, 4, scroll);
        out += 4u;
    } while (out != COLUMN_SCROLL + 4u * COLUMNS);

    m68k.d[0] = scroll;
    set_word(&m68k.d[1], line);
    set_word(&m68k.d[2], step);
    m68k.d[3] = 0xFFFFu;
    m68k.a[1] = out;
    m68k.a[5] = WAVE_HEIGHTS;
    codes = sum >> 16 ? X : 0u;
    if (scroll & 0x80000000u) codes |= N;
    if (scroll == 0u) codes |= Z;
    set_codes(CODES, codes);
    gen_native_charge(1290u);
}
