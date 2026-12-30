/* Sonic_RecordPos and Reset_Player_Position_Array: where the first player was and what was held, for Tails and the
 * camera. The console's tables have a place for every tick. */
#include "s3_piece.h"

#define ENTRY_RESET 0x00011EE0u
#define PLAYER_1 0xFFFFB000u
#define PLAYER_2_POSITIONS 0xFFFFE400u
#define PLAYER_1_BUTTONS 0xFFFFE400u
#define PLAYER_1_POSITIONS 0xFFFFE500u
#define PLAYER_1_INDEX 0xFFFFEE26u
#define PLAYER_2_INDEX 0xFFFFEE2Au
#define PLAYER_1_BUTTONS_NOW 0xFFFFF602u
#define TWO_PLAYERS 0xFFFFFFD8u

enum { NO_SLOT_LEFT = 0xFFFF };
enum { X_POSITION = 0x10, Y_POSITION = 0x14, STATUS = 0x2A, SLOTS = 64, SLOT_SIZE = 4 };

static void put_words(u32 first, u32 second)
{
    gen_store(m68k.a[1], 2, first);
    gen_store(m68k.a[1] + 2u, 2, second);
    m68k.a[1] += SLOT_SIZE;
}

static void put_position(void)
{
    put_words(gen_load(m68k.a[0] + X_POSITION, 2), gen_load(m68k.a[0] + Y_POSITION, 2));
}

static void step_index(u32 index_place)
{
    u32 index = gen_load(index_place + 1u, 1);
    u32 sum = index + SLOT_SIZE;
    u32 codes = 0u;
    gen_store(index_place + 1u, 1, sum);
    if (sum & BYTE_CARRY) codes |= X | C;
    if (sum & BYTE_SIGN) codes |= N;
    if (~index & sum & BYTE_SIGN) codes |= V;
    if ((sum & 0xFFu) == 0u) codes |= Z;
    m68k.sr = (u16)((m68k.sr & ~CODES) | codes);
}

static void record_position(u32 positions, u32 index_place)
{
    set_word(m68k.d[0], gen_load(index_place, 2));
    m68k.a[1] = positions + (u32)(s32)(s16)m68k.d[0];
    put_position();
    step_index(index_place);
}

static void record_buttons(void)
{
    u32 status = gen_load(m68k.a[0] + STATUS, 2);
    m68k.a[1] = PLAYER_1_BUTTONS + (u32)(s32)(s16)m68k.d[0];
    put_words(gen_load(PLAYER_1_BUTTONS_NOW, 2), status);
    m68k.sr = (u16)((m68k.sr & ~CODES_BUT_X) | (status & WORD_SIGN ? N : 0u) | (status ? 0u : Z));
}

static void record(void)
{
    if (gen_load(TWO_PLAYERS, 2)) {
        if (m68k.a[0] == PLAYER_1) {
            record_position(PLAYER_1_POSITIONS, PLAYER_1_INDEX);
            gen_native_charge(136u);
        } else {
            record_position(PLAYER_2_POSITIONS, PLAYER_2_INDEX);
            gen_native_charge(138u);
        }
    } else if (m68k.a[0] == PLAYER_1) {
        record_position(PLAYER_1_POSITIONS, PLAYER_1_INDEX);
        record_buttons();
        gen_native_charge(186u);
    } else {
        m68k.sr &= ~CODES_BUT_X;
        gen_native_charge(56u);
    }
}

static void fill_with_position(u32 positions)
{
    u32 slot;
    m68k.a[1] = positions;
    for (slot = 0u; slot < SLOTS; ++slot) put_position();
    set_word(m68k.d[0], NO_SLOT_LEFT);
}

static void reset(void)
{
    if (m68k.a[0] == PLAYER_1) {
        fill_with_position(PLAYER_1_POSITIONS);
        for (m68k.a[2] = PLAYER_1_BUTTONS; m68k.a[2] != PLAYER_1_POSITIONS; m68k.a[2] += SLOT_SIZE)
            gen_store(m68k.a[2], 4, 0u);
        gen_store(PLAYER_1_INDEX, 2, 0u);
        gen_native_charge(4010u);
    }
    if (gen_load(TWO_PLAYERS, 2)) {
        fill_with_position(PLAYER_2_POSITIONS);
        gen_store(PLAYER_2_INDEX, 2, 0u);
        gen_native_charge(2722u);
    }
    m68k.sr = (u16)((m68k.sr & ~CODES_BUT_X) | Z);
    gen_native_charge(58u);
}

void Sonic_RecordPos(void)
{
    if (m68k.pc == ENTRY_RESET) reset();
    else if (is_tick()) record();
}
