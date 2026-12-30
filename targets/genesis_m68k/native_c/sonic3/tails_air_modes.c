/* Tails in the air: he jumps, or falls, or starts to fly and carries Sonic */
#include "s3_player.h"

#define BUTTONS 0xFFFFF66Au
#define NEW_BUTTONS 0xFFFFF66Bu
#define CARRIES_SONIC 0xFFFFF73Eu
#define FLIGHT_FRAMES 0xF0u
#define PARTNER_BUTTONS 0xFFFFF604u
#define CPU_IDLE_FRAMES 0xFFFFF702u
#define IS_COMPETITION 0xFFFFFF08u
#define SONIC 0xFFFFB000u

enum { STEER_IN_AIR = 0x015A26, LEVEL_BOUNDS = 0x015AB6, HOLD_SONIC = 0x015040 };
enum { LEVEL_OUT = 0x015F18 };
enum { LEVEL_COLLISION = 0x015F78, FLY = 0x01543A, ANIMATE_FLIGHT = 0x0154C4, MOVE_AND_FALL = 0x0191F6, MOVE = 0x019216 };
enum { ENTRY_FALL_MODE = 0x0155AE, ENTRY_JUMP_BUTTON = 0x015C38 };
enum { Y_POSITION = 0x14, Y_SPEED = 0x1A, Y_RADIUS = 0x1E };
enum { X_RADIUS = 0x1F, FLIGHT_TIME = 0x25, STATUS = 0x2A };
enum { IS_FLYING = 0x2F, SPIN_DASH = 0x3D, IS_JUMPING = 0x40, NORMAL_Y_RADIUS = 0x44, NORMAL_X_RADIUS = 0x45 };
enum { IS_ROLLING = 4, ROLL_JUMPS = 0x10, IS_UNDER_WATER = 0x40 };
enum { JUMP_BUTTONS = 0x70 };
enum { WATER_LIFT = 0x28 };
enum { FASTEST_RISE = -0xFC0 };

static u32 has_pressed_jump(void)
{
    set_byte(m68k.d[0], gen_load(NEW_BUTTONS, 1) & JUMP_BUTTONS);
    return !branches(20u, !(m68k.d[0] & 0xFFu), 12u);
}

static void limit_rise(void)
{
    u32 speed = mine(Y_SPEED, 2), codes = m68k.sr & X;
    set_codes(CODES_BUT_X, mine(SPIN_DASH, 1) << 24, 0u);
    if (branches(12u, mine(SPIN_DASH, 1), 8u)) return;
    difference(2, speed, (u32)FASTEST_RISE & 0xFFFFu);
    carry(codes != 0u);
    if (branches(16u, (s16)speed >= FASTEST_RISE, 8u)) return;
    set_mine(Y_SPEED, 2, (u32)FASTEST_RISE);
    set_codes(CODES_BUT_X, (u32)FASTEST_RISE, 0u);
    gen_native_charge(16u);
}

static void uncurl(void)
{
    u32 low, all;
    set_byte(m68k.d[1], mine(Y_RADIUS, 1) - mine(NORMAL_Y_RADIUS, 1));
    set_word(m68k.d[1], (u32)(s32)(s8)m68k.d[1]);
    set_mine(Y_RADIUS, 1, mine(NORMAL_Y_RADIUS, 1));
    set_mine(X_RADIUS, 1, mine(NORMAL_X_RADIUS, 1));
    low = m68k.d[1] & 0xFFFFu;
    all = mine(Y_POSITION, 2) + low;
    set_mine(Y_POSITION, 2, all);
    carry(all >> 16);
    gen_native_charge(104u);
}

static void start_flight(void)
{
    set_codes(CODES_BUT_X, mine(IS_FLYING, 1) << 24, 0u);
    if (branches(12u, mine(IS_FLYING, 1), 12u) || !has_pressed_jump()) return;
    if (!branches(16u, gen_load(IS_COMPETITION, 2) == 2u, 8u)) {
        set_codes(CODES_BUT_X, gen_load(CPU_IDLE_FRAMES, 2), 0u);
        if (branches(12u, !gen_load(CPU_IDLE_FRAMES, 2), 8u)) return;
    }
    if (!branches(16u, !(mine(STATUS, 1) & IS_ROLLING), 8u)) uncurl();
    set_mine(STATUS, 1, mine(STATUS, 1) & ~(IS_ROLLING | ROLL_JUMPS));
    set_mine(IS_FLYING, 1, 1u);
    set_mine(FLIGHT_TIME, 1, FLIGHT_FRAMES);
    set_codes(CODES_BUT_X, FLIGHT_FRAMES << 24, 0u);
    gen_native_charge(52u);
    call(0x15CD6u, ANIMATE_FLIGHT);
}

static void use_jump_button(void)
{
    u32 is_wet = mine(STATUS, 1) & IS_UNDER_WATER, slowest = is_wet ? 0xFE00u : 0xFC00u;
    if (branches(12u, !mine(IS_JUMPING, 1), 8u)) {
        limit_rise();
        return;
    }
    set_word(m68k.d[1], slowest);
    if (branches(is_wet ? 52u : 46u, (s16)slowest <= (s16)mine(Y_SPEED, 2), 8u)) {
        start_flight();
        return;
    }
    set_byte(m68k.d[0], gen_load(BUTTONS, 1) & JUMP_BUTTONS);
    set_codes(CODES_BUT_X, m68k.d[0] & 0xFFu, 0u);
    if (branches(20u, m68k.d[0] & 0xFFu, 8u)) return;
    set_mine(Y_SPEED, 2, slowest);
    set_codes(CODES_BUT_X, slowest << 16, 0u);
    gen_native_charge(12u);
}

static void air_mode(void)
{
    u32 is_wet, at = m68k.pc == ENTRY_FALL_MODE ? 0x155C6u : 0x153D6u; /* the same code twice */
    enter(at + 4u);
    gen_native_charge(18u);
    use_jump_button();
    gen_native_charge(16u);
    leave();
    call(at + 4u, STEER_IN_AIR);
    call(at + 8u, LEVEL_BOUNDS);
    call(at + 0xCu, MOVE_AND_FALL);
    is_wet = mine(STATUS, 1) & IS_UNDER_WATER;
    set_codes(Z, is_wet, 0u);
    if (!branches(16u, !is_wet, 8u)) {
        set_mine(Y_SPEED, 2, difference(2, mine(Y_SPEED, 2), share_word(WATER_LIFT)));
        gen_native_charge(20u);
    }
    call(at + 0x20u, LEVEL_OUT);
    call(at + 0x24u, LEVEL_COLLISION);
    gen_native_charge(16u);
}

static void flight_mode(void)
{
    test(1, mine(0x2Fu, 1)); /* the flight's count */
    call(0x15400u, FLY);
    call(0x15404u, STEER_IN_AIR);
    call(0x15408u, LEVEL_BOUNDS);
    call(0x1540Cu, MOVE);
    call(0x15412u, LEVEL_OUT);
    call_as_object(0x1541Au, LEVEL_COLLISION);
    set_codes(CODES_BUT_X, gen_load(IS_COMPETITION, 2) << 16, 0u);
    if (!branches(12u, gen_load(IS_COMPETITION, 2), 8u)) {
        m68k.a[2] = CARRIES_SONIC;
        m68k.a[1] = SONIC;
        set_word(m68k.d[0], gen_load(PARTNER_BUTTONS, 2));
        set_codes(CODES_BUT_X, m68k.d[0] << 16, 0u);
        gen_native_charge(28u);
        call(0x15434u, HOLD_SONIC);
    }
    gen_native_charge(16u);
}

void Tails_AirModes(void)
{
    if (m68k.pc == ENTRY_JUMP_BUTTON) {
        use_jump_button();
        gen_native_charge(16u);
    } else if (m68k.pc == ENTRY_FALL_MODE) {
        drop_sonic();
        air_mode();
    } else if (branches(12u, mine(IS_FLYING, 1), 8u)) flight_mode();
    else air_mode();
}
