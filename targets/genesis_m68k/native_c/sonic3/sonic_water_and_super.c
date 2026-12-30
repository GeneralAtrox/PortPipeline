/* Sonic goes into the water and out of it; and what Super Sonic costs in rings */
#include "s3_player.h"

#define SPRITES_OF_SONIC 0x00140FE0u
#define BUBBLES_CODE 0x00016EFCu
#define WATER_HEIGHT 0xFFFFF646u
#define SPLASH_COUNT 0xFFFFF64Du
#define PALETTE_FRAMES 0xFFFFF65Cu
#define PALETTE_STATE 0xFFFFF65Fu
#define SUPER_FRAMES 0xFFFFF670u
#define HAS_WATER 0xFFFFF730u
#define LAST_PLAYER_FRAME 0xFFFFF766u
#define IS_SUPER 0xFFFFFE19u
#define UPDATES_RINGS 0xFFFFFE1Du
#define CLOCK_RUNS 0xFFFFFE1Eu
#define RINGS 0xFFFFFE20u
#define AIR_BUBBLES 0xFFFFCB2Cu

enum { ENTRY_SPEND_RINGS = 0x012A86, PLAY_SOUND = 0x00160A, SHOW_AIR = 0x017412 };
enum { ROUTINE = 5, SPRITES = 0xC, Y_POSITION = 0x14, X_SPEED = 0x18, Y_SPEED = 0x1A, ANIMATION = 0x20 };
enum { LAST_ANIMATION = 0x21, STATUS = 0x2A, CONTROL = 0x2E, INVINCIBLE = 0x35, IS_UNDER_WATER = 0x40, HURTS = 4 };
enum { SPLASH = 0x39, FASTEST_LEAP = -0x1000, BREATHES = 0x1C, FRAMES_PER_RING = 60 };

static void turn_back(void)
{
    gen_store(PALETTE_STATE, 1, 2u);
    gen_store(PALETTE_FRAMES, 2, 30u);
    gen_store(IS_SUPER, 1, 0u);
    gen_store(LAST_PLAYER_FRAME, 1, 0xFFu);
    set_mine(SPRITES, 4, SPRITES_OF_SONIC);
    set_mine(LAST_ANIMATION, 1, 1u);
    set_mine(INVINCIBLE, 1, 1u);
    set_speeds(0x600u, 0xCu, 0x80u);
    set_codes(CODES_BUT_X, mine(STATUS, 1) & IS_UNDER_WATER, 0u);
    if (!branches(136u, !(mine(STATUS, 1) & IS_UNDER_WATER), 8u)) set_speeds(0x300u, 6u, 0x40u);
}

static void spend_rings(void)
{
    u32 frames = gen_load(SUPER_FRAMES, 2), rings = gen_load(RINGS, 2);
    if (branches(12u, !test(1, gen_load(IS_SUPER, 1)), 12u) || !is_tick()) return;
    if (!branches(12u, !gen_load(CLOCK_RUNS, 1), 8u)) {
        frames = difference(2, frames, 1u);
        gen_store(SUPER_FRAMES, 2, frames);
        if (branches(16u, !(frames & 0x8000u), 12u)) return;
        gen_store(SUPER_FRAMES, 2, FRAMES_PER_RING);
        if (!branches(28u, rings == 0u, 8u)) {
            gen_store(UPDATES_RINGS, 1, gen_load(UPDATES_RINGS, 1) | 1u);
            gen_native_charge(20u);
            if (branches(16u, rings == 1u, 8u) || branches(16u, rings == 10u, 8u)
                || !branches(16u, rings != 100u, 8u)) {
                gen_store(UPDATES_RINGS, 1, gen_load(UPDATES_RINGS, 1) | 0x80u);
                gen_native_charge(20u);
            }
            gen_store(RINGS, 2, difference(2, rings, 1u));
            if (branches(16u, rings != 1u, 8u)) return;
        }
    }
    turn_back();
}

static void cross_water(u32 site)
{
    gen_store(SPLASH_COUNT, 1, sum(1, gen_load(SPLASH_COUNT, 1), 1u));
    m68k.a[1] = m68k.a[0];
    gen_native_charge(20u);
    call(site, SHOW_AIR);
}

static u32 splash(void)
{
    gen_store(m68k.a[6] + ANIMATION, 2, 0x100u);
    set_word(m68k.d[0], test(2, SPLASH));
    m68k.pc = PLAY_SOUND;
    gen_native_charge(36u);
    return 0u;
}

static u32 enter_water(void)
{
    u32 speed = mine(Y_SPEED, 2);
    set_codes(Z, mine(STATUS, 1) & IS_UNDER_WATER, 0u);
    if (branches(20u, mine(STATUS, 1) & IS_UNDER_WATER, 8u)) return 1u;
    set_mine(STATUS, 1, mine(STATUS, 1) | IS_UNDER_WATER);
    cross_water(0x11F4Cu);
    gen_native_charge(56u);
    gen_store(AIR_BUBBLES, 4, BUBBLES_CODE);
    gen_store(AIR_BUBBLES + 0x2Cu, 1, 0x81u);
    gen_store(AIR_BUBBLES + 0x40u, 4, m68k.a[0]);
    set_speeds(0x300u, 6u, 0x40u);
    if (!branches(12u, !gen_load(IS_SUPER, 1), 8u)) set_speeds(0x500u, 0x18u, 0x80u);
    if (branches(12u, test(1, mine(CONTROL, 1)), 8u)) return 1u;
    set_mine(X_SPEED, 2, (u32)((s16)mine(X_SPEED, 2) >> 1));
    set_mine(Y_SPEED, 2, (u32)((s16)speed >> 2));
    set_codes(CODES, mine(Y_SPEED, 2), (speed >> 1 & 1u) * (X | C));
    if (branches(48u, !mine(Y_SPEED, 2), 8u)) return 1u;
    return splash();
}

static u32 leave_water(void)
{
    u32 speed = mine(Y_SPEED, 2);
    set_codes(Z, mine(STATUS, 1) & IS_UNDER_WATER, 0u);
    if (branches(20u, !(mine(STATUS, 1) & IS_UNDER_WATER), 12u)) return 1u;
    set_mine(STATUS, 1, mine(STATUS, 1) & ~IS_UNDER_WATER);
    cross_water(0x11FBCu);
    set_speeds(0x600u, 0xCu, 0x80u);
    if (!branches(12u, !gen_load(IS_SUPER, 1), 8u)) set_speeds(0xA00u, 0x30u, 0x100u);
    if (!branches(16u, mine(ROUTINE, 1) == HURTS, 8u) && !branches(12u, mine(CONTROL, 1), 8u)) {
        set_word(m68k.d[0], speed);
        if (!branches(20u, (s16)speed < -0x400, 8u)) {
            set_mine(Y_SPEED, 2, speed << 1);
            carry(speed >> 15);
            gen_native_charge(16u);
        }
    }
    test(2, 0u);
    if (branches(16u, mine(ANIMATION, 1) == BREATHES, 12u)) return 1u;
    if (branches(12u, !mine(Y_SPEED, 2), 12u)) return 1u;
    if (!branches(16u, (s16)mine(Y_SPEED, 2) > FASTEST_LEAP, 8u)) {
        set_mine(Y_SPEED, 2, FASTEST_LEAP & 0xFFFFu);
        gen_native_charge(16u);
    }
    return splash();
}

static u32 check_water(void)
{
    if (!branches(12u, test(1, gen_load(HAS_WATER, 1)), 8u)) return 1u;
    set_word(m68k.d[0], gen_load(WATER_HEIGHT, 2));
    compare(2, m68k.d[0], mine(Y_POSITION, 2));
    return branches(24u, (s16)m68k.d[0] >= (s16)mine(Y_POSITION, 2), 8u) ? leave_water() : enter_water();
}

void Sonic_WaterAndSuper(void)
{
    u32 returns = 1u;
    if (m68k.pc == ENTRY_SPEND_RINGS) spend_rings();
    else returns = check_water();
    if (returns) gen_native_charge(16u);
}
