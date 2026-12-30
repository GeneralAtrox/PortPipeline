/* Sonic in the air meets the level: walls, ceilings, slopes and the floor, and what landing ends */
#include "s3_piece.h"

#define COLLISION_LAYER 0xFFFFF796u
#define PRIMARY_LAYER 0xFFFFF7B4u
#define SECONDARY_LAYER 0xFFFFF7B8u
#define PREFERS_FLOOR 0xFFFFF7C8u
#define CHAIN_COUNT 0xFFFFF7D0u
#define SHIELD_ANIMATION 0xFFFFCD08u
#define TAILS_OBJECT 0x000143B2u
#define put_mine(offset, size, value) move(m68k.a[0] + (offset), size, value)

enum { PLAY_SOUND = 0x00160A, COSINE_AND_SINE = 0x001FD4, ANGLE_OF = 0x00226C, RESET_TAILS_ON_FLOOR = 0x01619E };
enum { FLOOR = 0x010ACA, RIGHT_WALL = 0x010DD6, CEILING = 0x010E4E, LEFT_WALL = 0x011076 };
enum { ENTRY_TOUCH_FLOOR = 0x01302C, ENTRY_RESET_ON_FLOOR = 0x013038 };
enum { AFTER_FLAT_FLOOR = 0x012ECA, AFTER_SLOPE = 0x012EE4, AFTER_LEFT_FALL = 0x012F6E, AFTER_CEILING = 0x012FBC };
enum { AFTER_RIGHT_FALL = 0x01302A, AFTER_BOUNCE = 0x0130B6 };
enum { X_POSITION = 0x10, Y_POSITION = 0x14, X_SPEED = 0x18, Y_SPEED = 0x1A, GROUND_SPEED = 0x1C };
enum { Y_RADIUS = 0x1E, X_RADIUS = 0x1F, ANIMATION = 0x20, ANGLE = 0x26, FLIP_ANGLE = 0x27, STATUS = 0x2A, SHIELD = 0x2B };
enum { FLIP_TYPE = 0x2D, DOUBLE_JUMP = 0x2F, FLIPS_LEFT = 0x30, LOOK_DELAY = 0x39, STICKS_TO_CONVEX = 0x3C };
enum { SPIN_DASH = 0x3D, IS_JUMPING = 0x40, NORMAL_Y_RADIUS = 0x44, NORMAL_X_RADIUS = 0x45, SOLID_BIT = 0x46 };
enum { SIDE_SOLID_BIT = 0x47, PRIMARY_SOLID_BIT = 0xC, HAS_BUBBLE = 0x40 };
enum { IN_AIR = 2, IS_ROLLING = 4, ROLL_JUMPS = 0x10, IS_PUSHING = 0x20, IS_UNDER_WATER = 0x40, ROLLS = 2 };
enum { EIGHTH_TURN = 0x20, QUADRANT = 0xC0, IS_STEEP = 0x40, IS_SLOPED = 0x20 };
enum { GOES_LEFT = 0x40, GOES_UP = 0x80, GOES_RIGHT = 0xC0, FASTEST_LANDING = 0xFC0, FARTHEST_SNAP = 0x14 };
enum { BOUNCE = 0x780, BOUNCE_UNDER_WATER = 0x400, BOUNCE_SOUND = 0x44, BOUNCE_ANIMATION = 2 };

static void move(u32 place, int size, u32 value)
{
    gen_store(place, size, value);
    test(size, value);
}

static void add_to(u32 offset, u32 more)
{
    gen_store(m68k.a[0] + offset, 2, sum(2, mine(offset, 2), more));
}

static void take_from(u32 offset, u32 less)
{
    gen_store(m68k.a[0] + offset, 2, difference(2, mine(offset, 2), less));
}

static u32 is_inside(u32 site, u32 probe)
{
    call(site, probe);
    test(2, m68k.d[1]);
    return !branches(4u, !(m68k.d[1] & WORD_SIGN), 8u);
}

static void bounce_with_shield(void)
{
    u32 saved_1 = m68k.d[1], saved_2 = m68k.d[2];
    u32 is_wet = mine(STATUS, 1) & IS_UNDER_WATER;
    enter(AFTER_BOUNCE);
    set_word(m68k.d[2], is_wet ? BOUNCE_UNDER_WATER : BOUNCE);
    m68k.d[0] = difference(1, mine(ANGLE, 1), 0x40u);
    push_long(saved_2);
    push_long(saved_1);
    gen_native_charge(is_wet ? 106u : 100u);
    call(0x130DCu, COSINE_AND_SINE);
    m68k.a[7] += 8u;
    m68k.d[1] = (u32)((s16)m68k.d[1] * (s16)m68k.d[2] >> 8);
    add_to(X_SPEED, m68k.d[1]);
    m68k.d[0] = (u32)((s16)m68k.d[0] * (s16)m68k.d[2] >> 8);
    add_to(Y_SPEED, m68k.d[0]);
    m68k.d[1] = saved_1;
    m68k.d[2] = saved_2;
    put_mine(STATUS, 1, ((mine(STATUS, 1) | IN_AIR) & ~IS_PUSHING) | IS_ROLLING);
    put_mine(IS_JUMPING, 1, 1u);
    put_mine(STICKS_TO_CONVEX, 1, 0u);
    put_mine(Y_RADIUS, 1, 14u);
    put_mine(X_RADIUS, 1, 7u);
    put_mine(ANIMATION, 1, ROLLS);
    take_from(Y_POSITION, (u32)(s32)(s8)(14u - mine(NORMAL_Y_RADIUS, 1)));
    move(SHIELD_ANIMATION, 1, BOUNCE_ANIMATION);
    set_word(m68k.d[0], BOUNCE_SOUND);
    test(2, BOUNCE_SOUND);
    m68k.pc = PLAY_SOUND;
    gen_native_charge(412u);
}

static void stand_up(void)
{
    u32 height = mine(Y_RADIUS, 1);
    put_mine(Y_RADIUS, 1, mine(NORMAL_Y_RADIUS, 1));
    put_mine(X_RADIUS, 1, mine(NORMAL_X_RADIUS, 1));
    set_byte(m68k.d[0], height);
    if (branches(68u, !(mine(STATUS, 1) & IS_ROLLING), 8u)) return;
    put_mine(STATUS, 1, mine(STATUS, 1) & ~IS_ROLLING);
    put_mine(ANIMATION, 1, 0u);
    set_word(m68k.d[0], (u32)(s32)(s8)(height - mine(NORMAL_Y_RADIUS, 1)));
    add_to(Y_POSITION, m68k.d[0]);
    gen_native_charge(68u);
}

static u32 leave_air(void)
{
    put_mine(STATUS, 1, mine(STATUS, 1) & ~(IN_AIR | IS_PUSHING | ROLL_JUMPS));
    put_mine(IS_JUMPING, 1, 0u);
    move(CHAIN_COUNT, 2, 0u);
    put_mine(FLIP_ANGLE, 1, 0u);
    put_mine(FLIP_TYPE, 1, 0u);
    put_mine(FLIPS_LEFT, 1, 0u);
    put_mine(LOOK_DELAY, 1, 0u);
    if (branches(168u, !mine(DOUBLE_JUMP, 1), 8u)) return 1u;
    if (!branches(16u, !(mine(SHIELD, 1) & HAS_BUBBLE), 8u)) {
        bounce_with_shield();
        return 0u;
    }
    put_mine(DOUBLE_JUMP, 1, 0u);
    gen_native_charge(16u);
    return 1u;
}

static u32 reset_on_floor(void)
{
    u32 object = mine(0u, 4);
    if (branches(20u, object == TAILS_OBJECT, 12u)) {
        test(4, 0u);
        m68k.pc = RESET_TAILS_ON_FLOOR;
        return 0u;
    }
    stand_up();
    return leave_air();
}

static u32 touch_floor(void)
{
    if (branches(12u, mine(SPIN_DASH, 1), 8u)) return leave_air();
    put_mine(ANIMATION, 1, 0u);
    gen_native_charge(16u);
    return reset_on_floor();
}

static u32 lands(u32 return_address)
{
    m68k.a[7] -= 4u;
    gen_store(m68k.a[7], 4, return_address);
    gen_native_charge(18u);
    if (!touch_floor()) return 0u;
    m68k.a[7] += 4u;
    gen_native_charge(16u);
    return 1u;
}

static u32 lands_on_slope(u32 return_address)
{
    if (!lands(return_address)) return 0u;
    put_mine(GROUND_SPEED, 2, mine(Y_SPEED, 2));
    test(1, m68k.d[3]);
    if (!branches(24u, !(m68k.d[3] & BYTE_SIGN), 8u)) {
        gen_store(m68k.a[0] + GROUND_SPEED, 2, difference(2, 0u, mine(GROUND_SPEED, 2)));
        gen_native_charge(16u);
    }
    return 1u;
}

static void leave_left_wall(void)
{
    take_from(X_POSITION, m68k.d[1]);
    put_mine(X_SPEED, 2, 0u);
    gen_native_charge(32u);
}

static void leave_right_wall(void)
{
    add_to(X_POSITION, m68k.d[1]);
    put_mine(X_SPEED, 2, 0u);
    gen_native_charge(32u);
}

static void slide_along_wall(void)
{
    put_mine(GROUND_SPEED, 2, mine(Y_SPEED, 2));
    gen_native_charge(20u);
}

static void leave_both_walls(u32 left_site, u32 right_site)
{
    if (is_inside(left_site, LEFT_WALL)) leave_left_wall();
    if (is_inside(right_site, RIGHT_WALL)) leave_right_wall();
}

static void stop_rising(void)
{
    u32 speed = mine(Y_SPEED, 2);
    test(2, speed);
    if (branches(28u, !(speed & WORD_SIGN), 8u)) return;
    put_mine(Y_SPEED, 2, 0u);
    gen_native_charge(16u);
}

static u32 fall_on_floor(u32 site, u32 return_address)
{
    test(1, gen_load(PREFERS_FLOOR, 1));
    if (!branches(12u, gen_load(PREFERS_FLOOR, 1), 8u)) {
        test(2, mine(Y_SPEED, 2));
        if (branches(12u, mine(Y_SPEED, 2) & WORD_SIGN, 8u)) return 1u;
    }
    if (!is_inside(site, FLOOR)) return 1u;
    add_to(Y_POSITION, m68k.d[1]);
    put_mine(ANGLE, 1, m68k.d[3]);
    put_mine(Y_SPEED, 2, 0u);
    put_mine(GROUND_SPEED, 2, mine(X_SPEED, 2));
    gen_native_charge(64u);
    return lands(return_address);
}

static u32 is_too_deep(void)
{
    s8 limit;
    set_byte(m68k.d[2], difference(1, 0u, mine(Y_SPEED, 1) + 8u));
    limit = (s8)m68k.d[2];
    if (branches(24u, (s8)m68k.d[1] >= limit, 8u)) return 0u;
    compare(1, m68k.d[0], m68k.d[2]);
    return branches(4u, (s8)m68k.d[0] < limit, 8u);
}

static u32 go_down(void)
{
    leave_both_walls(0x12E58u, 0x12E6Au);
    if (!is_inside(0x12E7Cu, FLOOR) || is_too_deep()) return 1u;
    add_to(Y_POSITION, m68k.d[1]);
    put_mine(ANGLE, 1, m68k.d[3]);
    set_byte(m68k.d[0], sum(1, m68k.d[3], EIGHTH_TURN) & IS_STEEP);
    if (branches(48u, m68k.d[0] & IS_STEEP, 8u)) {
        put_mine(X_SPEED, 2, 0u);
        if (!branches(32u, (s16)mine(Y_SPEED, 2) <= FASTEST_LANDING, 8u)) {
            put_mine(Y_SPEED, 2, FASTEST_LANDING);
            gen_native_charge(16u);
        }
        return lands_on_slope(AFTER_SLOPE);
    }
    set_byte(m68k.d[0], sum(1, m68k.d[3], EIGHTH_TURN / 2u) & IS_SLOPED);
    if (!branches(20u, !(m68k.d[0] & IS_SLOPED), 8u)) {
        u32 speed = mine(Y_SPEED, 2);
        put_mine(Y_SPEED, 2, (u32)((s16)speed >> 1));
        m68k.sr = (u16)((m68k.sr & ~X) | (speed & 1u) * X);
        gen_native_charge(26u);
        return lands_on_slope(AFTER_SLOPE);
    }
    put_mine(Y_SPEED, 2, 0u);
    put_mine(GROUND_SPEED, 2, mine(X_SPEED, 2));
    gen_native_charge(36u);
    return lands(AFTER_FLAT_FLOOR);
}

static u32 go_left(void)
{
    if (is_inside(0x12EF4u, LEFT_WALL)) {
        leave_left_wall();
        slide_along_wall();
    }
    if (!is_inside(0x12F0Cu, CEILING)) return fall_on_floor(0x12F4Eu, AFTER_LEFT_FALL);
    set_word(m68k.d[1], difference(2, 0u, m68k.d[1]));
    compare(2, m68k.d[1], FARTHEST_SNAP);
    if (!branches(12u, (m68k.d[1] & 0xFFFFu) >= FARTHEST_SNAP, 8u)) {
        add_to(Y_POSITION, m68k.d[1]);
        stop_rising();
    } else if (is_inside(0x12F2Eu, RIGHT_WALL)) leave_right_wall();
    return 1u;
}

static u32 go_up(void)
{
    leave_both_walls(0x12F70u, 0x12F82u);
    if (!is_inside(0x12F94u, CEILING)) return 1u;
    take_from(Y_POSITION, m68k.d[1]);
    set_byte(m68k.d[0], sum(1, m68k.d[3], EIGHTH_TURN) & IS_STEEP);
    if (branches(36u, m68k.d[0] & IS_STEEP, 8u)) {
        put_mine(ANGLE, 1, m68k.d[3]);
        gen_native_charge(12u);
        return lands_on_slope(AFTER_CEILING);
    }
    put_mine(Y_SPEED, 2, 0u);
    gen_native_charge(16u);
    return 1u;
}

static u32 go_right(void)
{
    if (is_inside(0x12FCCu, RIGHT_WALL)) {
        leave_right_wall();
        slide_along_wall();
    }
    if (!is_inside(0x12FE4u, CEILING)) return fall_on_floor(0x1300Au, AFTER_RIGHT_FALL);
    take_from(Y_POSITION, m68k.d[1]);
    stop_rising();
    return 1u;
}

static u32 collide(void)
{
    u32 is_primary = mine(SOLID_BIT, 1) == PRIMARY_SOLID_BIT;
    u32 quadrant;
    gen_store(COLLISION_LAYER, 4, gen_load(is_primary ? PRIMARY_LAYER : SECONDARY_LAYER, 4));
    set_byte(m68k.d[5], mine(SIDE_SOLID_BIT, 1));
    set_word(m68k.d[1], mine(X_SPEED, 2));
    set_word(m68k.d[2], mine(Y_SPEED, 2));
    test(2, m68k.d[2]);
    gen_native_charge(is_primary ? 90u : 116u);
    call(0x12E32u, ANGLE_OF);
    quadrant = difference(1, m68k.d[0], EIGHTH_TURN) & QUADRANT;
    set_byte(m68k.d[0], quadrant);
    compare(1, quadrant, GOES_LEFT);
    if (branches(24u, quadrant == GOES_LEFT, 12u)) return go_left();
    compare(1, quadrant, GOES_UP);
    if (branches(8u, quadrant == GOES_UP, 12u)) return go_up();
    compare(1, quadrant, GOES_RIGHT);
    if (branches(8u, quadrant == GOES_RIGHT, 12u)) return go_right();
    return go_down();
}

void Sonic_DoLevelCollision(void)
{
    u32 returns;
    if (m68k.pc == ENTRY_TOUCH_FLOOR) returns = touch_floor();
    else if (m68k.pc == ENTRY_RESET_ON_FLOOR) returns = reset_on_floor();
    else returns = collide();
    if (returns) gen_native_charge(16u);
}
