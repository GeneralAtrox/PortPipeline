/* Tails in the air meets the level: walls, ceilings, slopes and the floor, and what landing ends */
#include "s3_piece.h"

#define COLLISION_LAYER 0xFFFFF796u
#define PRIMARY_LAYER 0xFFFFF7B4u
#define SECONDARY_LAYER 0xFFFFF7B8u
#define PREFERS_FLOOR 0xFFFFF7C9u
#define CHAIN_COUNT 0xFFFFF7D0u
#define put_mine(offset, size, value) move(m68k.a[0] + (offset), size, value)

enum { ANGLE_OF = 0x00226C, FLOOR = 0x010ACA, RIGHT_WALL = 0x010DD6, CEILING = 0x010E4E, LEFT_WALL = 0x011076 };
enum { ENTRY_TOUCH_FLOOR = 0x016192, ENTRY_RESET_ON_FLOOR = 0x01619E };
enum { X_POSITION = 0x10, Y_POSITION = 0x14, X_SPEED = 0x18, Y_SPEED = 0x1A, GROUND_SPEED = 0x1C };
enum { Y_RADIUS = 0x1E, X_RADIUS = 0x1F, ANIMATION = 0x20, ANGLE = 0x26, FLIP_ANGLE = 0x27, STATUS = 0x2A };
enum { FLIP_TYPE = 0x2D, FLIES = 0x2F, FLIPS_LEFT = 0x30, LOOK_DELAY = 0x39 };
enum { SPIN_DASH = 0x3D, IS_JUMPING = 0x40, NORMAL_Y_RADIUS = 0x44, NORMAL_X_RADIUS = 0x45, SOLID_BIT = 0x46 };
enum { SIDE_SOLID_BIT = 0x47, PRIMARY_SOLID_BIT = 0xC };
enum { IN_AIR = 2, IS_ROLLING = 4, ROLL_JUMPS = 0x10, IS_PUSHING = 0x20 };
enum { EIGHTH_TURN = 0x20, QUADRANT = 0xC0, IS_STEEP = 0x40, IS_SLOPED = 0x20 };
enum { GOES_LEFT = 0x40, GOES_UP = 0x80, GOES_RIGHT = 0xC0, FASTEST_LANDING = 0xFC0, FARTHEST_SNAP = 0x14 };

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

static void leave_air(void)
{
    put_mine(STATUS, 1, mine(STATUS, 1) & ~(IN_AIR | IS_PUSHING | ROLL_JUMPS));
    put_mine(IS_JUMPING, 1, 0u);
    move(CHAIN_COUNT, 2, 0u);
    put_mine(FLIP_ANGLE, 1, 0u);
    put_mine(FLIP_TYPE, 1, 0u);
    put_mine(FLIPS_LEFT, 1, 0u);
    put_mine(LOOK_DELAY, 1, 0u);
    put_mine(FLIES, 1, 0u);
    gen_native_charge(172u);
}

static void touch_floor(void)
{
    if (!branches(12u, mine(SPIN_DASH, 1), 8u)) {
        put_mine(ANIMATION, 1, 0u);
        gen_native_charge(16u);
        stand_up();
    }
    leave_air();
}

static void land(u32 back)
{
    enter(back);
    gen_native_charge(18u);
    touch_floor();
    leave();
    gen_native_charge(16u);
}

static void land_on_slope(u32 back)
{
    land(back);
    put_mine(GROUND_SPEED, 2, mine(Y_SPEED, 2));
    test(1, m68k.d[3]);
    if (branches(24u, !(m68k.d[3] & BYTE_SIGN), 8u)) return;
    gen_store(m68k.a[0] + GROUND_SPEED, 2, difference(2, 0u, mine(GROUND_SPEED, 2)));
    gen_native_charge(16u);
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
    set_codes(CODES_BUT_X, speed, 0u);
    if (branches(28u, !(speed & WORD_SIGN), 8u)) return;
    put_mine(Y_SPEED, 2, 0u);
    gen_native_charge(16u);
}

static void fall_on_floor(u32 site, u32 back)
{
    test(1, gen_load(PREFERS_FLOOR, 1));
    if (!branches(12u, gen_load(PREFERS_FLOOR, 1), 8u)) {
        test(2, mine(Y_SPEED, 2));
        if (branches(12u, mine(Y_SPEED, 2) & WORD_SIGN, 8u)) return;
    }
    if (!is_inside(site, FLOOR)) return;
    add_to(Y_POSITION, m68k.d[1]);
    put_mine(ANGLE, 1, m68k.d[3]);
    put_mine(Y_SPEED, 2, 0u);
    put_mine(GROUND_SPEED, 2, mine(X_SPEED, 2));
    gen_native_charge(64u);
    land(back);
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

static void go_down(void)
{
    leave_both_walls(0x15FBEu, 0x15FD0u);
    if (!is_inside(0x15FE2u, FLOOR) || is_too_deep()) return;
    add_to(Y_POSITION, m68k.d[1]);
    put_mine(ANGLE, 1, m68k.d[3]);
    set_byte(m68k.d[0], sum(1, m68k.d[3], EIGHTH_TURN) & IS_STEEP);
    if (branches(48u, m68k.d[0] & IS_STEEP, 8u)) {
        put_mine(X_SPEED, 2, 0u);
        if (!branches(32u, (s16)mine(Y_SPEED, 2) <= FASTEST_LANDING, 8u)) {
            put_mine(Y_SPEED, 2, FASTEST_LANDING);
            gen_native_charge(16u);
        }
        land_on_slope(0x1604Au);
        return;
    }
    set_byte(m68k.d[0], sum(1, m68k.d[3], EIGHTH_TURN / 2u) & IS_SLOPED);
    if (!branches(20u, !(m68k.d[0] & IS_SLOPED), 8u)) {
        u32 speed = mine(Y_SPEED, 2);
        put_mine(Y_SPEED, 2, (u32)((s16)speed >> 1));
        m68k.sr = (u16)((m68k.sr & ~X) | (speed & 1u) * X);
        gen_native_charge(26u);
        land_on_slope(0x1604Au);
        return;
    }
    put_mine(Y_SPEED, 2, 0u);
    put_mine(GROUND_SPEED, 2, mine(X_SPEED, 2));
    gen_native_charge(36u);
    land(0x16030u);
}

static void go_left(void)
{
    if (is_inside(0x1605Au, LEFT_WALL)) {
        leave_left_wall();
        slide_along_wall();
    }
    if (!is_inside(0x16072u, CEILING)) {
        fall_on_floor(0x160B4u, 0x160D4u);
        return;
    }
    set_word(m68k.d[1], difference(2, 0u, m68k.d[1]));
    compare(2, m68k.d[1], FARTHEST_SNAP);
    if (!branches(12u, (m68k.d[1] & 0xFFFFu) >= FARTHEST_SNAP, 8u)) {
        add_to(Y_POSITION, m68k.d[1]);
        stop_rising();
    } else if (is_inside(0x16094u, RIGHT_WALL)) leave_right_wall();
}

static void go_up(void)
{
    leave_both_walls(0x160D6u, 0x160E8u);
    if (!is_inside(0x160FAu, CEILING)) return;
    take_from(Y_POSITION, m68k.d[1]);
    set_byte(m68k.d[0], sum(1, m68k.d[3], EIGHTH_TURN) & IS_STEEP);
    if (branches(36u, m68k.d[0] & IS_STEEP, 8u)) {
        put_mine(ANGLE, 1, m68k.d[3]);
        gen_native_charge(12u);
        land_on_slope(0x16122u);
        return;
    }
    put_mine(Y_SPEED, 2, 0u);
    gen_native_charge(16u);
}

static void go_right(void)
{
    if (is_inside(0x16132u, RIGHT_WALL)) {
        leave_right_wall();
        slide_along_wall();
    }
    if (!is_inside(0x1614Au, CEILING)) {
        fall_on_floor(0x16170u, 0x16190u);
        return;
    }
    take_from(Y_POSITION, m68k.d[1]);
    stop_rising();
}

static void collide(void)
{
    u32 is_primary = mine(SOLID_BIT, 1) == PRIMARY_SOLID_BIT;
    u32 quadrant;
    gen_store(COLLISION_LAYER, 4, gen_load(is_primary ? PRIMARY_LAYER : SECONDARY_LAYER, 4));
    set_byte(m68k.d[5], mine(SIDE_SOLID_BIT, 1));
    set_word(m68k.d[1], mine(X_SPEED, 2));
    set_word(m68k.d[2], mine(Y_SPEED, 2));
    test(2, m68k.d[2]);
    gen_native_charge(is_primary ? 90u : 116u);
    call(0x15F98u, ANGLE_OF);
    quadrant = difference(1, m68k.d[0], EIGHTH_TURN) & QUADRANT;
    set_byte(m68k.d[0], quadrant);
    compare(1, quadrant, quadrant == GOES_LEFT || quadrant == GOES_UP ? quadrant : GOES_RIGHT);
    if (branches(24u, quadrant == GOES_LEFT, 12u)) go_left();
    else if (branches(8u, quadrant == GOES_UP, 12u)) go_up();
    else if (branches(8u, quadrant == GOES_RIGHT, 12u)) go_right();
    else go_down();
}

void Tails_DoLevelCollision(void)
{
    if (m68k.pc == ENTRY_TOUCH_FLOOR) touch_floor();
    else if (m68k.pc == ENTRY_RESET_ON_FLOOR) {
        stand_up();
        leave_air();
    } else collide();
    gen_native_charge(16u);
}
