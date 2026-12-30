/* A second press in a jump: the shields' powers, the insta-shield, or Super Sonic; and the jump's height */
#include "s3_piece.h"

#define BUTTONS 0xFFFFF602u
#define NEW_BUTTONS 0xFFFFF603u
#define IS_SUPER 0xFFFFFE19u
#define CLOCK_RUNS 0xFFFFFE1Eu
#define RINGS 0xFFFFFE20u
#define EMERALDS 0xFFFFFFB0u
#define SHIELD_ANIMATION 0xFFFFCD08u
#define CAMERA_DELAY 0xFFFFEE24u

enum { PLAY_SOUND = 0x00160A, RESET_POSITIONS = 0x011EE0, TURN_SUPER = 0x012A22 };
enum { X_SPEED = 0x18, Y_SPEED = 0x1A, GROUND_SPEED = 0x1C, STATUS = 0x2A, POWERS = 0x2B, DOUBLE_JUMP = 0x2F };
enum { SPIN_DASH = 0x3D, IS_JUMPING = 0x40, FACES_LEFT = 1, ROLL_JUMPS = 0x10, IS_UNDER_WATER = 0x40 };
enum { HAS_SHIELD = 1, IS_INVINCIBLE = 2, HAS_FIRE = 0x10, HAS_LIGHTNING = 0x20, HAS_BUBBLE = 0x40 };
enum { JUMP_BUTTONS = 0x70, ALL_EMERALDS = 7, SUPER_RINGS = 50, FASTEST_RISE = -0xFC0, FIRE_DASH = 0x800 };
enum { INSTA_SHIELD_SOUND = 0x42, FIRE_SOUND = 0x43, BUBBLE_SOUND = 0x44, LIGHTNING_SOUND = 0x45 };

static u32 has_power(u32 power)
{
    u32 has = mine(POWERS, 1) & power;
    m68k.sr = (u16)((m68k.sr & ~Z) | (has == 0u) * Z);
    return has;
}

static void use_double_jump(void)
{
    set_mine(DOUBLE_JUMP, 1, test(1, 1u));
    gen_native_charge(16u);
}

static void leave_for_sound(u32 sound)
{
    set_word(m68k.d[0], test(2, sound));
    m68k.pc = PLAY_SOUND;
}

static u32 use_shield(u32 sound)
{
    gen_store(SHIELD_ANIMATION, 1, 1u);
    use_double_jump();
    leave_for_sound(sound);
    gen_native_charge(36u);
    return 0u;
}

static void dash_with_fire(void)
{
    u32 left = mine(STATUS, 1) & FACES_LEFT;
    set_word(m68k.d[0], left ? 0u - FIRE_DASH : FIRE_DASH);
    if (left) m68k.sr |= X;
    set_mine(X_SPEED, 2, m68k.d[0]);
    set_mine(GROUND_SPEED, 2, m68k.d[0]);
    set_mine(Y_SPEED, 2, 0u);
    gen_store(CAMERA_DELAY, 2, 0x2000u);
    gen_store(SHIELD_ANIMATION, 1, 1u);
    set_mine(DOUBLE_JUMP, 1, 1u);
    test(2, 0x2000u);
    gen_native_charge(left ? 124u : 122u);
    call(0x12986u, RESET_POSITIONS);
    leave_for_sound(FIRE_SOUND);
    gen_native_charge(20u);
}

static u32 can_turn_super(void)
{
    u32 emeralds = gen_load(EMERALDS, 2), rings = gen_load(RINGS, 2);
    compare(2, emeralds, ALL_EMERALDS);
    if (branches(16u, emeralds < ALL_EMERALDS, 8u)) return 0u;
    compare(2, rings, SUPER_RINGS);
    if (branches(16u, rings < SUPER_RINGS, 8u)) return 0u;
    return branches(12u, test(1, gen_load(CLOCK_RUNS, 1)), 8u);
}

static u32 use_power(void)
{
    if (branches(16u, has_power(IS_INVINCIBLE), 12u)) return 1u;
    if (!branches(16u, !has_power(HAS_FIRE), 8u)) {
        dash_with_fire();
        return 0u;
    }
    if (!branches(16u, !has_power(HAS_LIGHTNING), 8u)) {
        set_mine(Y_SPEED, 2, 0u - 0x580u);
        set_mine(IS_JUMPING, 1, 0u);
        gen_native_charge(32u);
        return use_shield(LIGHTNING_SOUND);
    }
    if (!branches(16u, !has_power(HAS_BUBBLE), 8u)) {
        set_mine(X_SPEED, 2, 0u);
        set_mine(GROUND_SPEED, 2, 0u);
        set_mine(Y_SPEED, 2, 0x800u);
        gen_native_charge(48u);
        return use_shield(BUBBLE_SOUND);
    }
    if (can_turn_super()) {
        m68k.pc = TURN_SUPER;
        return 0u;
    }
    if (branches(16u, has_power(HAS_SHIELD), 8u)) return 1u;
    return use_shield(INSTA_SHIELD_SOUND);
}

static u32 jump_again(void)
{
    if (branches(12u, test(1, mine(DOUBLE_JUMP, 1)), 12u)) return 1u;
    set_byte(m68k.d[0], test(1, gen_load(NEW_BUTTONS, 1) & JUMP_BUTTONS));
    if (branches(20u, !(m68k.d[0] & 0xFFu), 12u)) return 1u;
    set_mine(STATUS, 1, mine(STATUS, 1) & ~ROLL_JUMPS);
    if (branches(32u, !test(1, gen_load(IS_SUPER, 1)), 8u)) return use_power();
    use_double_jump();
    return 1u;
}

static void limit_rise(void)
{
    if (branches(12u, test(1, mine(SPIN_DASH, 1)), 8u)) return;
    compare(2, mine(Y_SPEED, 2), FASTEST_RISE & 0xFFFFu);
    if (branches(16u, (s16)mine(Y_SPEED, 2) >= FASTEST_RISE, 8u)) return;
    set_mine(Y_SPEED, 2, test(2, FASTEST_RISE & 0xFFFFu));
    gen_native_charge(16u);
}

static u32 control_jump(void)
{
    u32 is_wet = mine(STATUS, 1) & IS_UNDER_WATER;
    set_word(m68k.d[1], is_wet ? 0xFE00u : 0xFC00u);
    gen_native_charge(is_wet ? 40u : 34u);
    if (branches(12u, (s16)m68k.d[1] <= (s16)mine(Y_SPEED, 2), 12u)) return jump_again();
    set_byte(m68k.d[0], test(1, gen_load(BUTTONS, 1) & JUMP_BUTTONS));
    if (branches(20u, m68k.d[0] & 0xFFu, 8u)) return 1u;
    set_mine(Y_SPEED, 2, test(2, m68k.d[1] & 0xFFFFu));
    gen_native_charge(12u);
    return 1u;
}

void Sonic_JumpAbilities(void)
{
    u32 returns = 1u;
    if (branches(12u, !test(1, mine(IS_JUMPING, 1)), 8u)) limit_rise();
    else returns = control_jump();
    if (returns) gen_native_charge(16u);
}
