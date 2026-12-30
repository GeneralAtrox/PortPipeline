/* Tails goes into the water and out of it */
#include "s3_player.h"

#define BUBBLES_CODE 0x00016EFCu
#define WATER_HEIGHT 0xFFFFF646u
#define SPLASH_COUNT 0xFFFFF64Du
#define CPU_STATE 0xFFFFF708u
#define HAS_WATER 0xFFFFF730u
#define AIR_BUBBLES 0xFFFFCB76u

enum { PLAY_SOUND = 0x00160A, SHOW_AIR = 0x017412 };
enum { ROUTINE = 5, Y_POSITION = 0x14, X_SPEED = 0x18, Y_SPEED = 0x1A, ANIMATION = 0x20 };
enum { STATUS = 0x2A, CONTROL = 0x2E, IS_UNDER_WATER = 0x40, HURTS = 4 };
enum { SPLASH = 0x39, FASTEST_LEAP = -0x1000, BREATHES = 0x1C, FLIES_IN = 4 };

static void cross_water(u32 site)
{
    gen_store(SPLASH_COUNT, 1, sum(1, gen_load(SPLASH_COUNT, 1), 1u));
    m68k.a[1] = m68k.a[0];
    gen_native_charge(20u);
    call(site, SHOW_AIR);
}

static u32 is_held(void)
{
    if (branches(16u, gen_load(CPU_STATE, 2) == FLIES_IN, 8u)) return 0u;
    return branches(12u, test(1, mine(CONTROL, 1)), 8u);
}

static void splash(void)
{
    gen_store(m68k.a[6] + ANIMATION, 2, 0x100u);
    set_word(m68k.d[0], test(2, SPLASH));
    m68k.pc = PLAY_SOUND;
    gen_native_charge(36u);
}

static void enter_water(void)
{
    u32 speed = mine(Y_SPEED, 2);
    if (branches(20u, mine(STATUS, 1) & IS_UNDER_WATER, 8u)) return;
    set_mine(STATUS, 1, mine(STATUS, 1) | IS_UNDER_WATER);
    cross_water(0x152A4u);
    gen_native_charge(56u);
    gen_store(AIR_BUBBLES, 4, BUBBLES_CODE);
    gen_store(AIR_BUBBLES + 0x2Cu, 1, 0x81u);
    gen_store(AIR_BUBBLES + 0x40u, 4, m68k.a[0]);
    set_speeds(0x300u, 6u, 0x40u);
    if (is_held()) return;
    set_mine(X_SPEED, 2, (u32)((s16)mine(X_SPEED, 2) >> 1));
    set_mine(Y_SPEED, 2, (u32)((s16)speed >> 2));
    set_codes(CODES, 0u, (speed >> 1 & 1u) * (X | C));
    if (branches(48u, !mine(Y_SPEED, 2), 8u)) return;
    splash();
}

static void leave_water(void)
{
    u32 speed = mine(Y_SPEED, 2);
    set_codes(Z, mine(STATUS, 1) & IS_UNDER_WATER, 0u);
    if (branches(20u, !(mine(STATUS, 1) & IS_UNDER_WATER), 8u)) return;
    set_mine(STATUS, 1, mine(STATUS, 1) & ~IS_UNDER_WATER);
    cross_water(0x15304u);
    set_speeds(0x600u, 0xCu, 0x80u);
    if (!branches(16u, mine(ROUTINE, 1) == HURTS, 8u) && !is_held()) {
        set_word(m68k.d[0], speed);
        if (!branches(20u, (s16)speed < -0x400, 8u)) {
            set_mine(Y_SPEED, 2, speed << 1);
            carry(speed >> 15);
            gen_native_charge(16u);
        }
    }
    test(2, 0u);
    if (branches(16u, mine(ANIMATION, 1) == BREATHES, 12u)) return;
    if (branches(12u, !mine(Y_SPEED, 2), 12u)) return;
    if (!branches(16u, (s16)mine(Y_SPEED, 2) > FASTEST_LEAP, 8u)) {
        set_mine(Y_SPEED, 2, FASTEST_LEAP & 0xFFFFu);
        gen_native_charge(16u);
    }
    splash();
}

static void check_water(void)
{
    set_codes(CODES_BUT_X, gen_load(HAS_WATER, 1), 0u);
    if (!branches(12u, gen_load(HAS_WATER, 1), 8u)) return;
    set_word(m68k.d[0], gen_load(WATER_HEIGHT, 2));
    compare(2, m68k.d[0], mine(Y_POSITION, 2));
    if (branches(24u, (s16)m68k.d[0] >= (s16)mine(Y_POSITION, 2), 8u)) leave_water();
    else enter_water();
}

void Tails_Water(void)
{
    check_water();
    if (m68k.pc != PLAY_SOUND) gen_native_charge(16u);
}
