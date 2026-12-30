/* Tails left behind: how long he has been out of sight, and his start again beside Sonic */
#include "s3_piece.h"

#define HUMAN_FRAMES 0xFFFFF702u
#define FRAMES_AWAY 0xFFFFF704u
#define CPU_STATE 0xFFFFF708u
#define is_seen(object) (gen_load((object) + RENDER_FLAGS, 1) & 0x80u)
#define LAST_GROUND 0xFFFFF700u

enum { ENTRY_RESET = 0x014B58 };
enum { RENDER_FLAGS = 4, X_POSITION = 0x10, Y_POSITION = 0x14 };
enum { STATUS = 0x2A, CONTROL = 0x2E, FLIGHT = 0x2F };
enum { GROUND = 0x42, IN_AIR = 2, IS_ON_OBJECT = 8 };
enum { WAITS = 2, IS_FLOWN = 0x81, MOST_AWAY = 300 };
enum { FAR_AWAY = 0x7F00 };

static void reset(void)
{
    gen_store(HUMAN_FRAMES, 2, 0u);
    gen_store(FRAMES_AWAY, 2, 0u);
    gen_store(CPU_STATE, 2, WAITS);
    set_mine(CONTROL, 1, IS_FLOWN);
    set_mine(STATUS, 1, IN_AIR);
    set_mine(X_POSITION, 2, FAR_AWAY);
    set_mine(Y_POSITION, 2, 0u);
    set_mine(FLIGHT, 1, test(1, 0u));
    gen_native_charge(128u);
}

static u32 is_on_other_ground(void)
{
    if (branches(16u, !(mine(STATUS, 1) & IS_ON_OBJECT), 8u)) return 0u;
    m68k.d[0] = gen_load(LAST_GROUND, 2);
    m68k.a[3] = (u32)(s32)(s16)mine(GROUND, 2);
    if (!branches(36u, m68k.d[0] != gen_load(m68k.a[3], 2), 8u)) return 0u;
    gen_native_charge(10u);
    return 1u;
}

static u32 is_away_too_long(void)
{
    u32 frames = gen_load(FRAMES_AWAY, 2) + 1u;
    gen_store(FRAMES_AWAY, 2, frames);
    carry(frames >> 16);
    return !branches(32u, (frames & 0xFFFFu) < MOST_AWAY, 18u);
}

static void check_distance(void)
{
    if (branches(12u, is_seen(m68k.a[0]), 8u)) {
        gen_store(FRAMES_AWAY, 2, 0u);
        gen_native_charge(16u);
    } else if (is_on_other_ground() || is_away_too_long()) {
        reset();
        return;
    }
    m68k.a[3] = (u32)(s32)(s16)mine(GROUND, 2);
    gen_store(LAST_GROUND, 2, test(2, gen_load(m68k.a[3], 2)));
    gen_native_charge(28u);
}

void Tails_CheckDistance(void)
{
    if (m68k.pc == ENTRY_RESET) reset();
    else check_distance();
    gen_native_charge(16u);
}
