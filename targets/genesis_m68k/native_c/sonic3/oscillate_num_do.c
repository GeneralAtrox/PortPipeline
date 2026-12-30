/* OscillateNumDo: the sixteen swinging values that platforms and water follow, once in a tick. */
#include "s3_piece.h"

#define RATES_AND_LIMITS 0x000059A0u
#define PLAYER_ROUTINE 0xFFFFB005u
#define DIRECTIONS 0xFFFFFE6Eu
#define OSCILLATORS 0xFFFFFE70u
#define TWO_PLAYERS 0xFFFFFFD8u

enum { NO_CHANNEL_LEFT = 0xFFFF };
enum { DYING = 6, CHANNELS = 16, CHANNEL_SIZE = 4, SPEED = 2 };

static u32 is_player_dying(void)
{
    u32 routine = gen_load(PLAYER_ROUTINE, 1);
    u32 codes = 0u;
    if ((routine - DYING) & BYTE_SIGN) codes |= N;
    else if (routine & BYTE_SIGN) codes |= V;
    if (routine == DYING) codes |= Z;
    m68k.sr = (u16)((m68k.sr & ~CODES_BUT_X) | codes);
    return routine >= DYING;
}

static u32 step_value(u32 speed)
{
    u32 value = gen_load(m68k.a[1], 2);
    u32 sum = value + (speed & 0xFFFFu);
    set_word(m68k.d[0], speed);
    gen_store(m68k.a[1] + SPEED, 2, speed);
    gen_store(m68k.a[1], 2, sum);
    m68k.sr = (u16)((m68k.sr & ~CODES) | (sum & 0x10000u ? X : 0u));
    return (sum & 0xFFFFu) >> 8;
}

static void oscillate(u32 direction)
{
    u32 rate = gen_load(m68k.a[2], 2);
    u32 limit = gen_load(m68k.a[2] + 2u, 2);
    u32 speed = gen_load(m68k.a[1] + SPEED, 2);
    m68k.a[2] += 4u;
    set_word(m68k.d[2], rate);
    set_word(m68k.d[4], limit);
    if (m68k.d[3] & direction) {
        gen_native_charge(108u);
        if (step_value(speed - rate) < limit) {
            m68k.d[3] &= ~direction;
            gen_native_charge(8u);
        }
    } else {
        gen_native_charge(106u);
        if (step_value(speed + rate) >= limit) {
            m68k.d[3] |= direction;
            gen_native_charge(16u);
        }
    }
    m68k.a[1] += CHANNEL_SIZE;
}

void OscillateNumDo(void)
{
    u32 channel, directions;
    if (!is_tick()) return;
    gen_native_charge(28u);
    if (gen_load(TWO_PLAYERS, 2)) {
        gen_native_charge(10u);
    } else if (is_player_dying()) {
        gen_native_charge(34u);
        return;
    } else {
        gen_native_charge(32u);
    }
    m68k.a[1] = OSCILLATORS;
    m68k.a[2] = RATES_AND_LIMITS;
    set_word(m68k.d[3], gen_load(DIRECTIONS, 2));
    for (channel = CHANNELS; channel; --channel) oscillate(1u << (channel - 1u));
    m68k.d[1] = NO_CHANNEL_LEFT;
    directions = m68k.d[3] & 0xFFFFu;
    gen_store(DIRECTIONS, 2, directions);
    m68k.sr = (u16)(m68k.sr | (directions & WORD_SIGN ? N : 0u) | (directions ? 0u : Z));
    gen_native_charge(48u);
}
