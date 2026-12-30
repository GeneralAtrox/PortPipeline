/* Player_AnglePos: a player on the ground follows it, takes its angle, or leaves it. */
#include "s3_piece.h"

#define FIND_FLOOR 0x000105A0u
#define FIND_WALL 0x000107E8u
#define FIRST_ANGLE 0xFFFFF768u
#define SECOND_ANGLE 0xFFFFF76Au
#define COLLISION_LAYER 0xFFFFF796u
#define PRIMARY_LAYER 0xFFFFF7B4u
#define SECONDARY_LAYER 0xFFFFF7B8u
#define ZONE_AND_ACT 0xFFFFFE10u

enum { X_POSITION = 0x10, Y_POSITION = 0x14, X_SPEED = 0x18, Y_SPEED = 0x1A, Y_RADIUS = 0x1E, X_RADIUS = 0x1F };
enum { LAST_ANIMATION = 0x21, ANGLE = 0x26, STATUS = 0x2A, STICKS_TO_CONVEX = 0x3C, WALL_GRIP = 0x41, SOLID_BIT = 0x46 };
enum { IN_AIR = 2, ON_OBJECT = 8, IS_PUSHING = 0x20, PRIMARY_SOLID_BIT = 0xC };
enum { ON_LEFT_WALL = 0x40, ON_CEILING = 0x80, ON_RIGHT_WALL = 0xC0, QUADRANT = 0xC0 };
enum { EIGHTH_TURN = 0x20, NO_ANGLE = 3, IS_ODD = 1, WALL_ANGLE = 0xC0, GRIP_FRAMES = 3 };
enum { FARTHEST_SNAP = 14, LEAST_SNAP = 4, BLOCK_SIZE = 16, IN_BLOCK = 0xF, FLIP_X = 0x400, FLIP_Y = 0x800 };

static void set_all_but_x(u32 codes)
{
    m68k.sr = (u16)((m68k.sr & ~CODES_BUT_X) | codes);
}

static void choose_collision_layer(void)
{
    u32 bit = mine(SOLID_BIT, 1);
    gen_store(COLLISION_LAYER, 4, gen_load(bit == PRIMARY_SOLID_BIT ? PRIMARY_LAYER : SECONDARY_LAYER, 4));
    set_byte(m68k.d[5], bit);
    gen_native_charge(bit == PRIMARY_SOLID_BIT ? 66u : 92u);
}

static u32 extended_field(u32 offset)
{
    return (u32)(s32)(s8)mine(offset, 1) & 0xFFFFu;
}

static u32 quadrant_of(u32 angle)
{
    u32 is_negative = angle & BYTE_SIGN;
    u32 rounded;
    gen_native_charge(is_negative ? 58u : 56u);
    if (branches(0u, !((angle + EIGHTH_TURN) & BYTE_SIGN), 8u)) {
        rounded = is_negative ? angle : angle - 1u;
        gen_native_charge(30u);
    } else {
        rounded = is_negative ? angle - 1u : angle;
        gen_native_charge(40u);
    }
    return (rounded + EIGHTH_TURN) & QUADRANT;
}

static u32 selection_clocks(u32 quadrant)
{
    if (quadrant == ON_LEFT_WALL) return 18u;
    if (quadrant == ON_CEILING) return 38u;
    return quadrant == ON_RIGHT_WALL ? 58u : 60u;
}

static u32 is_inverted(u32 quadrant)
{
    return quadrant == ON_LEFT_WALL || quadrant == ON_CEILING;
}

static const struct {
    u32 first_call, second_call, angle_return, first_clocks, second_clocks;
} sides[] = {
    {0x10040u, 0x1006Eu, 0x10078u, 92u, 96u}, {0x102A8u, 0x102D8u, 0x102E2u, 100u, 100u},
    {0x101FAu, 0x1022Au, 0x10234u, 100u, 100u}, {0x1012Au, 0x10156u, 0x10160u, 96u, 92u},
};

/* One of the two probes: across the ground by half the width, and to it by half the height */
static void find_ground(u32 quadrant, u32 is_second)
{
    u32 is_wall = quadrant & ON_LEFT_WALL, inverted = is_inverted(quadrant);
    u32 x = mine(X_POSITION, 2), y = mine(Y_POSITION, 2);
    u32 width = extended_field(X_RADIUS), height = extended_field(Y_RADIUS);
    u32 goes_back = is_second ^ (quadrant == ON_LEFT_WALL || quadrant == ON_RIGHT_WALL);
    m68k.a[3] = inverted ? 0u - BLOCK_SIZE : BLOCK_SIZE;
    m68k.a[4] = is_second ? SECOND_ANGLE : FIRST_ANGLE;
    if (is_wall) {
        set_word(m68k.d[2], goes_back ? y - width : y + width);
        m68k.d[0] = height;
        set_word(m68k.d[3], inverted ? difference(2, x, height) ^ IN_BLOCK : sum(2, x, height));
        set_word(m68k.d[6], inverted ? FLIP_X : 0u);
    } else {
        set_word(m68k.d[2], inverted ? (y - height) ^ IN_BLOCK : y + height);
        m68k.d[0] = !inverted && goes_back ? (0u - width) & 0xFFFFu : width;
        set_word(m68k.d[3], inverted && goes_back ? difference(2, x, width) : sum(2, x, m68k.d[0]));
        set_word(m68k.d[6], inverted ? FLIP_Y : 0u);
    }
    test(2, m68k.d[6]);
    gen_native_charge(is_second ? sides[quadrant >> 6].second_clocks : sides[quadrant >> 6].first_clocks);
    call(is_second ? sides[quadrant >> 6].second_call : sides[quadrant >> 6].first_call, is_wall ? FIND_WALL : FIND_FLOOR);
}

static void find_both_grounds(u32 quadrant)
{
    find_ground(quadrant, 0u);
    m68k.a[7] -= 2u;
    gen_store(m68k.a[7], 2, m68k.d[1]);
    gen_native_charge(8u);
    find_ground(quadrant, 1u);
    set_word(m68k.d[0], gen_load(m68k.a[7], 2));
    m68k.a[7] += 2u;
    gen_native_charge(26u);
    enter(sides[quadrant >> 6].angle_return);
    leave();
}

static void snap_angle(void)
{
    u32 turned = mine(ANGLE, 1) + EIGHTH_TURN;
    set_byte(m68k.d[2], turned & QUADRANT);
    set_mine(ANGLE, 1, m68k.d[2]);
    carry(turned & BYTE_CARRY);
    gen_native_charge(56u);
}

static u32 follows_ground_angle(void)
{
    u32 turn = (m68k.d[2] & 0xFFu) - mine(ANGLE, 1);
    gen_native_charge(16u);
    carry(turn & (BYTE_CARRY | BYTE_SIGN));
    if (!branches(0u, !(turn & BYTE_SIGN), 8u)) {
        turn = 0u - turn;
        gen_native_charge(4u);
    }
    set_byte(m68k.d[0], turn);
    gen_native_charge(8u);
    return !branches(0u, (turn & 0xFFu) >= EIGHTH_TURN, 8u);
}

static void take_nearer_ground(void)
{
    u32 first = m68k.d[0];
    u32 second = m68k.d[1];
    if ((s16)second > (s16)first) {
        set_byte(m68k.d[2], gen_load(FIRST_ANGLE, 1));
        set_word(m68k.d[3], second);
        set_word(m68k.d[1], first);
        gen_native_charge(58u);
    } else {
        set_byte(m68k.d[2], gen_load(SECOND_ANGLE, 1));
        set_word(m68k.d[3], first);
        gen_native_charge(40u);
    }
    if (!branches(0u, m68k.d[2] & IS_ODD, 8u) && follows_ground_angle()) {
        set_mine(ANGLE, 1, m68k.d[2]);
        gen_native_charge(28u);
    } else {
        snap_angle();
    }
}

static void move_to_ground(u32 quadrant)
{
    u32 axis = quadrant & ON_LEFT_WALL ? X_POSITION : Y_POSITION;
    u32 position = mine(axis, 2);
    u32 distance = m68k.d[1] & 0xFFFFu;
    u32 moved = is_inverted(quadrant) ? position - distance : position + distance;
    u32 left = is_inverted(quadrant) ? moved : position;
    u32 result = is_inverted(quadrant) ? position : moved;
    u32 codes = moved & WORD_SIGN ? N : 0u;
    set_mine(axis, 2, moved);
    if (moved & WORD_CARRY) codes |= C;
    if ((moved & 0xFFFFu) == 0u) codes |= Z;
    if ((left ^ result) & (distance ^ result) & WORD_SIGN) codes |= V;
    carry(moved & WORD_CARRY);
    set_all_but_x(codes);
    gen_native_charge(16u);
}

static void leave_ground(void)
{
    set_mine(STATUS, 1, (mine(STATUS, 1) | IN_AIR) & ~IS_PUSHING);
    set_mine(LAST_ANIMATION, 1, 1u);
    carry(0u);
    set_all_but_x(0u);
    gen_native_charge(56u);
}

/* The ground falls away less in a shorter pass. A step in it is as high as ever. */
static u32 longest_snap(u32 snap)
{
    snap = (snap * gen_native_hz() + gen_sim_hz() - 1u) / gen_sim_hz();
    return snap < LEAST_SNAP ? LEAST_SNAP : snap;
}

static u32 is_ground_too_far(u32 quadrant)
{
    u32 snap;
    gen_native_charge(12u);
    if (branches(0u, mine(STICKS_TO_CONVEX, 1), 8u)) return 0u;
    snap = mine(quadrant & ON_LEFT_WALL ? Y_SPEED : X_SPEED, 1);
    gen_native_charge(24u);
    if (!branches(0u, !(snap & BYTE_SIGN), 8u)) {
        snap = BYTE_CARRY - snap;
        gen_native_charge(4u);
    }
    snap += LEAST_SNAP;
    if (!branches(0u, snap < FARTHEST_SNAP, 8u)) {
        snap = FARTHEST_SNAP;
        gen_native_charge(8u);
    }
    if (s3_shares) snap = longest_snap(snap);
    set_byte(m68k.d[0], snap);
    gen_native_charge(4u);
    return branches(0u, (s8)m68k.d[1] > (s32)snap, 8u);
}

static void grip_wall(u32 frames)
{
    set_mine(WALL_GRIP, 1, frames);
    set_mine(ANGLE, 1, WALL_ANGLE);
    gen_native_charge(32u);
}

static void sink_into_ground(u32 quadrant)
{
    u32 zone_and_act;
    gen_native_charge(26u);
    if (quadrant != ON_RIGHT_WALL) {
        set_all_but_x(N | C);
        return;
    }
    zone_and_act = gen_load(ZONE_AND_ACT, 2);
    set_all_but_x(zone_and_act & WORD_SIGN ? N : 0u);
    gen_native_charge(12u);
    if (!branches(0u, zone_and_act, 8u)) grip_wall(GRIP_FRAMES);
}

static void rise_to_ground(u32 quadrant)
{
    u32 grip;
    gen_native_charge(24u);
    if (quadrant == ON_RIGHT_WALL) {
        grip = mine(WALL_GRIP, 1);
        gen_native_charge(12u);
        if (branches(0u, grip, 8u)) {
            grip_wall(grip - (is_tick() ? 1u : 0u));
            carry(0u);
            set_all_but_x(N);
            return;
        }
    }
    move_to_ground(quadrant);
}

static void settle_on_ground(u32 quadrant)
{
    s32 distance = (s16)m68k.d[1];
    gen_native_charge(20u);
    if (branches(0u, distance == 0, 8u)) {
        set_all_but_x(Z);
    } else if (distance < -FARTHEST_SNAP) {
        sink_into_ground(quadrant);
    } else if (distance < 0) {
        rise_to_ground(quadrant);
    } else {
        gen_native_charge(10u);
        if (is_ground_too_far(quadrant)) leave_ground();
        else move_to_ground(quadrant);
    }
}

void Player_AnglePos(void)
{
    u32 is_on_object, quadrant;
    choose_collision_layer();
    is_on_object = mine(STATUS, 1) & ON_OBJECT;
    gen_store(FIRST_ANGLE, 1, is_on_object ? 0u : NO_ANGLE);
    gen_store(SECOND_ANGLE, 1, is_on_object ? 0u : NO_ANGLE);
    gen_native_charge(16u);
    if (!branches(0u, !is_on_object, 8u)) {
        m68k.d[0] = 0u;
        set_all_but_x(Z);
        gen_native_charge(44u);
        return;
    }
    quadrant = quadrant_of(mine(ANGLE, 1));
    gen_native_charge(selection_clocks(quadrant));
    find_both_grounds(quadrant);
    take_nearer_ground();
    settle_on_ground(quadrant);
}
