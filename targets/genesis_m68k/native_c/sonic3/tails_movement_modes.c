/* Tails' ways to move on foot and rolling, with the spin dash and the jump itself. In the air: tails_air_modes.c */
#include "s3_player.h"

#define BUTTONS 0xFFFFF66Au
#define NEW_BUTTONS 0xFFFFF66Bu
#define CHECKS_WALLS 0xFFFFF664u
#define SONIC 0xFFFFB000u
#define CAMERA_DELAY 0xFFFFEE24u
#define OTHER_CAMERA_DELAY 0xFFFFEE28u
#define DASH_SPEEDS 0x00015DCEu

enum { PLAY_SOUND = 0x00160A, COSINE_AND_SINE = 0x001FD4, FOLLOW_FLOOR = 0x00FFA4, ROOM_OVERHEAD = 0x010A8A };
enum { RIGHT_WALL = 0x010BA2, LEFT_WALL = 0x011076, KILL = 0x011562, WALK = 0x0155F0, ROLL = 0x0158F8 };
enum { LEVEL_BOUNDS = 0x015AB6, START_ROLL = 0x015B12 };
enum { SLOPE_RESIST = 0x015E64, ROLL_REPEL = 0x015E9A, SLOPE_REPEL = 0x015ED6 };
enum { MOVE = 0x019216 };
enum { ENTRY_WALK_MODE = 0x01536C, ENTRY_ROLL_MODE = 0x01554C, AIR_MODE = 0x0153D0, FALL_MODE = 0x0155AE };
enum { JUMP_BUTTON = 0x015C38, FLY = 0x01543A, ANIMATE_FLIGHT = 0x0154C4 };
enum { X_POSITION = 0x10, Y_POSITION = 0x14, X_SPEED = 0x18, Y_SPEED = 0x1A, GROUND_SPEED = 0x1C, Y_RADIUS = 0x1E };
enum { X_RADIUS = 0x1F, ANIMATION = 0x20, ANGLE = 0x26, STATUS = 0x2A, AIR_LEFT = 0x2C, STICKS_TO_CONVEX = 0x3C };
enum { IS_HELD = 0x2E, SPIN_DASH = 0x3D, DASH_CHARGE = 0x3E, IS_JUMPING = 0x40, NORMAL_Y_RADIUS = 0x44, NORMAL_X_RADIUS = 0x45 };
enum { FACES_LEFT = 1, IN_AIR = 2, IS_ROLLING = 4, ROLL_JUMPS = 0x10, IS_PUSHING = 0x20, IS_UNDER_WATER = 0x40 };
enum { HOLDS_DOWN = 2, JUMP_BUTTONS = 0x70, ROLLS = 2, DUCKS = 8, SPINS = 9, DUST_SPLASHES = 2, LEAST_AIR = 12 };
enum { JUMP_SOUND = 0x62, CHARGE_SOUND = 0xFFAB, DASH_SOUND = 0xFFB6, LEAST_ROOM = 6 };
enum { JUMP = 0x680, WATER_JUMP = 0x380, CHARGE_STEP = 0x200, FULL_CHARGE = 0x800 };

/* Where the original calls the same things */
typedef struct {
    u32 bounds, move, floor, repel, right_wall, left_wall;
} Sites;
static const Sites walks = {0x15398, 0x1539C, 0x153A2, 0x153A6, 0x153B0, 0x153BE};
static const Sites rolls = {0x15576, 0x1557A, 0x15580, 0x15584, 0x1558E, 0x1559C};
static const Sites starts_dash = {0x15D22, 0, 0x15D26, 0, 0x15D30, 0x15D3E};
static const Sites charges_dash = {0x15E36, 0, 0x15E3A, 0, 0x15E44, 0x15E52};

static void keep_off_walls(const Sites *at)
{
    set_codes(CODES_BUT_X, gen_load(CHECKS_WALLS, 1) << 24, 0u);
    if (!branches(12u, !gen_load(CHECKS_WALLS, 1), 8u)) {
        call(at->right_wall, RIGHT_WALL);
        set_codes(CODES_BUT_X, m68k.d[1] << 16, 0u);
        if (branches(4u, m68k.d[1] & 0x8000u, 12u)) {
            m68k.pc = KILL;
            return;
        }
        call_as_object(at->left_wall, LEFT_WALL);
        set_codes(CODES_BUT_X, m68k.d[1] << 16, 0u);
        if (!branches(4u, !(m68k.d[1] & 0x8000u), 8u)) {
            set_mine(X_POSITION, 2, difference(2, mine(X_POSITION, 2), m68k.d[1]));
            gen_native_charge(16u);
        }
    }
    gen_native_charge(16u);
}

static void end_spin_dash_mode(const Sites *at)
{
    call(at->bounds, LEVEL_BOUNDS);
    call(at->floor, FOLLOW_FLOOR);
    keep_off_walls(at);
}

static u32 has_pressed_jump(void)
{
    set_byte(m68k.d[0], gen_load(NEW_BUTTONS, 1) & JUMP_BUTTONS);
    set_codes(CODES_BUT_X, m68k.d[0] & 0xFFu, 0u);
    return !branches(20u, !(m68k.d[0] & 0xFFu), 12u);
}

static void curl_up(void)
{
    set_mine(Y_RADIUS, 1, 14u);
    set_mine(X_RADIUS, 1, 7u);
    set_mine(ANIMATION, 1, ROLLS);
    gen_native_charge(48u);
}

static void leap(void)
{
    u32 speed = JUMP, is_wet = mine(STATUS, 1) & IS_UNDER_WATER;
    if (is_wet) speed = WATER_JUMP;
    set_word(m68k.d[2], speed);
    m68k.d[0] = difference(1, mine(ANGLE, 1), 0x40u);
    gen_native_charge(is_wet ? 64u : 58u);
    call(0x15BBCu, COSINE_AND_SINE);
    m68k.d[1] = (u32)((s16)m68k.d[1] * (s16)speed >> 8);
    set_mine(X_SPEED, 2, mine(X_SPEED, 2) + m68k.d[1]);
    m68k.d[0] = (u32)((s16)m68k.d[0] * (s16)speed >> 8);
    speed = mine(Y_SPEED, 2) + (m68k.d[0] & 0xFFFFu);
    set_mine(Y_SPEED, 2, speed);
    carry(speed >> 16);
}

static u32 jumps(void)
{
    if (!has_pressed_jump()) return 0u;
    m68k.d[0] = sum(1, mine(ANGLE, 1), 0x80u);
    gen_native_charge(24u);
    call_as_object(0x15B92u, ROOM_OVERHEAD);
    compare(2, m68k.d[1], LEAST_ROOM);
    if (branches(8u, (s16)m68k.d[1] < LEAST_ROOM, 12u)) return 0u;
    leap();
    gen_native_charge((m68k.d[2] & 0xFFFFu) == JUMP ? 260u : 252u);
    set_mine(STATUS, 1, (mine(STATUS, 1) | IN_AIR) & ~IS_PUSHING);
    m68k.a[7] += 4u;
    set_mine(IS_JUMPING, 1, 1u);
    set_mine(STICKS_TO_CONVEX, 1, 0u);
    set_word(m68k.d[0], test(2, JUMP_SOUND));
    call(0x15BEEu, PLAY_SOUND);
    set_mine(Y_RADIUS, 1, mine(NORMAL_Y_RADIUS, 1));
    set_mine(X_RADIUS, 1, mine(NORMAL_X_RADIUS, 1));
    set_codes(CODES_BUT_X, mine(NORMAL_X_RADIUS, 1) << 24, 0u);
    if (branches(56u, mine(STATUS, 1) & IS_ROLLING, 8u)) {
        set_codes(Z, mine(STATUS, 1) & ROLL_JUMPS, 0u);
        set_mine(STATUS, 1, mine(STATUS, 1) | ROLL_JUMPS);
        gen_native_charge(20u);
        return 1u;
    }
    curl_up();
    set_mine(STATUS, 1, mine(STATUS, 1) | IS_ROLLING);
    set_word(m68k.d[0], (u32)(s32)(s8)(14u - mine(NORMAL_Y_RADIUS, 1)));
    set_mine(Y_POSITION, 2, difference(2, mine(Y_POSITION, 2), m68k.d[0]));
    gen_native_charge(64u);
    return 1u;
}

static void start_spin_dash(void)
{
    set_mine(ANIMATION, 1, SPINS);
    set_word(m68k.d[0], test(2, CHARGE_SOUND));
    gen_native_charge(24u);
    call(0x15D00u, PLAY_SOUND);
    m68k.a[7] += 4u;
    set_mine(SPIN_DASH, 1, 1u);
    set_mine(DASH_CHARGE, 2, 0u);
    compare(1, mine(AIR_LEFT, 1), LEAST_AIR);
    if (!branches(56u, mine(AIR_LEFT, 1) < LEAST_AIR, 8u)) {
        gen_store(m68k.a[6] + ANIMATION, 1, test(1, DUST_SPLASHES));
        gen_native_charge(16u);
    }
    end_spin_dash_mode(&starts_dash);
}

static void release_spin_dash(void)
{
    u32 speed, delay;
    curl_up();
    set_mine(Y_POSITION, 2, mine(Y_POSITION, 2) + 1u);
    set_mine(SPIN_DASH, 1, 0u);
    m68k.d[0] = 2u * mine(DASH_CHARGE, 1);
    speed = gen_load(DASH_SPEEDS + m68k.d[0], 2);
    delay = 2u * (speed - 0x800u) & 0x1F00u;
    set_word(m68k.d[0], 0x2000u - delay);
    carry(delay != 0u);
    m68k.a[1] = CAMERA_DELAY;
    if (!branches(136u, m68k.a[0] == SONIC, 8u)) {
        m68k.a[1] = OTHER_CAMERA_DELAY;
        gen_native_charge(8u);
    }
    gen_store(m68k.a[1], 2, m68k.d[0]);
    if (!branches(24u, !(mine(STATUS, 1) & FACES_LEFT), 8u)) {
        carry(speed != 0u);
        speed = 0u - speed;
        gen_native_charge(16u);
    }
    set_mine(GROUND_SPEED, 2, speed);
    set_mine(STATUS, 1, mine(STATUS, 1) | IS_ROLLING);
    gen_store(m68k.a[6] + ANIMATION, 1, 0u);
    set_word(m68k.d[0], test(2, DASH_SOUND));
    gen_native_charge(44u);
    call(0x15DC6u, PLAY_SOUND);
    gen_native_charge(10u);
}

static void charge_spin_dash(void)
{
    u32 power = mine(DASH_CHARGE, 2);
    if (!branches(12u, power == 0u, 8u)) {
        set_word(m68k.d[0], power >> 5);
        set_mine(DASH_CHARGE, 2, power - (u32)share((s32)(power >> 5)));
        carry(0u);
        gen_native_charge(54u);
    }
    if (!has_pressed_jump()) return;
    set_mine(ANIMATION, 2, SPINS << 8);
    set_word(m68k.d[0], test(2, CHARGE_SOUND));
    gen_native_charge(24u);
    call(0x15E0Eu, PLAY_SOUND);
    power = mine(DASH_CHARGE, 2) + CHARGE_STEP;
    set_mine(DASH_CHARGE, 2, power);
    carry(0u);
    if (branches(36u, (power & 0xFFFFu) < FULL_CHARGE, 8u)) return;
    set_mine(DASH_CHARGE, 2, FULL_CHARGE);
    gen_native_charge(16u);
}

static u32 spin_dashes(void)
{
    if (!branches(12u, mine(SPIN_DASH, 1), 8u)) {
        if (branches(16u, mine(ANIMATION, 1) != DUCKS, 8u) || !has_pressed_jump()) return 0u;
        start_spin_dash();
        return 1u;
    }
    set_byte(m68k.d[0], gen_load(BUTTONS, 1));
    if (branches(22u, m68k.d[0] & HOLDS_DOWN || !is_tick(), 12u)) charge_spin_dash();
    else release_spin_dash();
    m68k.a[7] += 4u;
    gen_native_charge(8u);
    recenter_camera();
    end_spin_dash_mode(&charges_dash);
    return 1u;
}

static u32 is_cut_short_by_spin_dash(void)
{
    enter(0x15388u);
    gen_native_charge(18u);
    if (spin_dashes()) return 1u;
    leave();
    gen_native_charge(16u);
    return 0u;
}

static u32 is_cut_short_by_jump(u32 back)
{
    u32 is_cut;
    enter(back);
    gen_native_charge(18u);
    is_cut = jumps();
    gen_native_charge(16u);
    if (!is_cut) leave();
    return is_cut;
}

static void finish_on_ground(const Sites *at)
{
    call(at->bounds, LEVEL_BOUNDS);
    call(at->move, MOVE);
    call(at->floor, FOLLOW_FLOOR);
    call(at->repel, SLOPE_REPEL);
    keep_off_walls(at);
}

static void walk_mode(void)
{
    drop_sonic();
    if (is_cut_short_by_spin_dash() || is_cut_short_by_jump(0x1538Cu)) return;
    call(0x1538Cu, SLOPE_RESIST);
    call(0x15390u, WALK);
    call(0x15394u, START_ROLL);
    finish_on_ground(&walks);
}

static void roll_mode(void)
{
    drop_sonic();
    if (!branches(12u, test(1, mine(SPIN_DASH, 1)), 8u) && is_cut_short_by_jump(0x1556Eu)) return;
    call(0x1556Eu, ROLL_REPEL);
    call(0x15572u, ROLL);
    finish_on_ground(&rolls);
}

void Tails_AirModes(void);
void Tails_Flight(void);

void Tails_MovementModes(void)
{
    switch (m68k.pc) {
    case AIR_MODE: case FALL_MODE: case JUMP_BUTTON:
        Tails_AirModes();
        return;
    case FLY: case ANIMATE_FLIGHT:
        Tails_Flight();
        return;
    }
    if (m68k.pc == ENTRY_WALK_MODE) walk_mode();
    else if (m68k.pc == ENTRY_ROLL_MODE) roll_mode();
    else {
        jumps();
        gen_native_charge(16u);
    }
}
