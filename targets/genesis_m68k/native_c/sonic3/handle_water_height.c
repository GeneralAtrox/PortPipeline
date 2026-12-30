/* Handle_Water_Height: the level's water, the line where the picture's palette changes, and the splashes. The water
 * itself moves once in a tick, the line follows the camera in every pass. */
#include "s3_piece.h"

#define MOVE_WATER_SURFACES 0x0000539Au
#define MOVE_WATER_LEVEL 0x00005216u
#define SPLASH_PLAYERS 0x00005598u
#define PLAYER_ROUTINE 0xFFFFB005u
#define PLAYER_IS_LOCKED 0xFFFFEE30u
#define CAMERA_X 0xFFFFEE78u
#define CAMERA_Y 0xFFFFEE7Cu
#define HINT_LINE 0xFFFFF625u
#define WATER_LEVEL 0xFFFFF646u
#define MEAN_WATER_LEVEL 0xFFFFF648u
#define IS_UNDER_WATER 0xFFFFF64Eu
#define WATER_IN_LEVEL 0xFFFFF730u
#define ZONE_AND_ACT 0xFFFFFE10u

enum { DYING = 6, HYDROCITY_1 = 0x100, FIRST_WATER_X = 0x900, LAST_LINE = 0xDF, NO_LINE = 0xFF };

static void set_all_codes(u32 codes)
{
    m68k.sr = (u16)((m68k.sr & ~CODES) | codes);
}

static void move_water(void)
{
    if (branches(12u, gen_load(PLAYER_IS_LOCKED, 1), 8u)) return;
    if (branches(16u, gen_load(PLAYER_ROUTINE, 1) >= DYING, 8u)) return;
    compare(1, gen_load(PLAYER_ROUTINE, 1), DYING);
    call(0x50F4u, MOVE_WATER_SURFACES);
    call(0x50F8u, MOVE_WATER_LEVEL);
}

static u32 is_before_hydrocity_water(void)
{
    if (branches(16u, gen_load(ZONE_AND_ACT, 2) != HYDROCITY_1, 8u)) return 0u;
    return branches(16u, gen_load(CAMERA_X, 2) < FIRST_WATER_X, 8u);
}

static u32 is_all_under_water(u32 depth, u32 borrow)
{
    if (branches(24u, !depth, 8u)) return 1u;
    if (branches(0u, !borrow, 8u)) return 0u;
    return !branches(4u, !(depth & WORD_SIGN), 8u);
}

static void show_no_water_line(u32 borrow)
{
    gen_store(HINT_LINE, 1, NO_LINE);
    gen_native_charge(32u);
    set_all_codes(borrow | N);
}

void Handle_Water_Height(void)
{
    u32 water, camera, line, borrow;
    if (branches(12u, !gen_load(WATER_IN_LEVEL, 1), 12u)) {
        set_all_codes((m68k.sr & X) | Z);
        call(0x5146u, SPLASH_PLAYERS);
        gen_native_charge(16u);
        return;
    }
    if (is_tick()) move_water();
    water = gen_load(MEAN_WATER_LEVEL, 2);
    m68k.d[0] = water;
    gen_store(IS_UNDER_WATER, 1, 0u);
    gen_store(WATER_LEVEL, 2, water);
    gen_native_charge(44u);
    if (is_before_hydrocity_water()) {
        show_no_water_line(0u);
        return;
    }
    camera = gen_load(CAMERA_Y, 2);
    borrow = water < camera ? X : 0u;
    m68k.d[0] = (water - camera) & 0xFFFFu;
    if (is_all_under_water(m68k.d[0], borrow)) {
        gen_store(IS_UNDER_WATER, 1, 1u);
        gen_native_charge(16u);
        show_no_water_line(borrow);
        return;
    }
    if (!branches(8u, m68k.d[0] < LAST_LINE, 8u)) {
        m68k.d[0] = NO_LINE;
        gen_native_charge(8u);
    }
    line = m68k.d[0];
    gen_store(HINT_LINE, 1, line);
    set_all_codes(borrow | (line & BYTE_SIGN ? N : 0u));
    gen_native_charge(12u);
    call(0x5146u, SPLASH_PLAYERS);
    gen_native_charge(16u);
}
