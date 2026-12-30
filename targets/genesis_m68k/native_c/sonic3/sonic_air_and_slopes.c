/* Sonic in the air and on slopes: steering, the level's edges, the start of a roll, what slopes do, and levelling out */
#include "s3_player.h"

#define BUTTONS 0xFFFFF602u
#define CAMERA_LEFT 0xFFFFEE14u
#define CAMERA_RIGHT 0xFFFFEE16u
#define CAMERA_BOTTOM 0xFFFFEE1Au
#define IGNORES_BOTTOM 0xFFFFF665u

enum { PLAY_SOUND = 0x00160A, COSINE_AND_SINE = 0x001FD4, KILL = 0x011562 };
enum { ENTRY_LEVEL_BOUNDS = 0x01274E, ENTRY_START_ROLL = 0x0127AA };
enum { ENTRY_SLOPE_RESIST = 0x012CCC, ENTRY_ROLL_REPEL = 0x012D14, ENTRY_SLOPE_REPEL = 0x012D50 };
enum { ENTRY_LEVEL_OUT = 0x012DB2, ENTRY_JUMP_ABILITIES = 0x0128DA, ENTRY_TURN_SUPER = 0x012A22 };
enum { X_POSITION = 0x10, X_FRACTION = 0x12, Y_POSITION = 0x14, X_SPEED = 0x18, Y_SPEED = 0x1A };
enum { GROUND_SPEED = 0x1C, Y_RADIUS = 0x1E, X_RADIUS = 0x1F, ANIMATION = 0x20, ANGLE = 0x26, FLIP_ANGLE = 0x27 };
enum { STATUS = 0x2A, POWERS = 0x2B, FLIP_TYPE = 0x2D, FLIPS_LEFT = 0x30, FLIP_PACE = 0x31 };
enum { MOVE_LOCK = 0x32, STICKS_TO_CONVEX = 0x3C };
enum { FACES_LEFT = 1, IN_AIR = 2, IS_ROLLING = 4, ROLL_JUMPS = 0x10 };
enum { HOLDS_DOWN = 2, HOLDS_LEFT = 4, HOLDS_RIGHT = 8, ROLLS = 2 };
enum { FASTEST_DRAG = 0xFC00 };
enum { LEFT_MARGIN = 0x10, RIGHT_MARGIN = 0x128, SCREEN_HEIGHT = 0xE0, LEAST_ROLL = 0x80, STUCK_ROLL = 0x200 };
enum { ROLL_SOUND = 0x3C, LEAST_SLIDE = 0xD, LEAST_GRIP = 0x280 };

static u32 shift_right(u32 value, u32 count)
{
    u32 result = (u32)((s32)value >> count);
    set_codes(CODES, result, (value >> (count - 1u) & 1u) * (X | C));
    return result;
}

static void face(u32 left)
{
    set_mine(STATUS, 1, (mine(STATUS, 1) & ~FACES_LEFT) | left);
    gen_native_charge(20u);
}

static void push_left(void)
{
    face(1u);
    set_word(m68k.d[0], difference(2, m68k.d[0], m68k.d[5]));
    set_word(m68k.d[1], difference(2, 0u, m68k.d[6]));
    if (branches(16u, (s16)m68k.d[0] > (s16)m68k.d[1], 8u)) return;
    set_word(m68k.d[0], sum(2, m68k.d[0], m68k.d[5]));
    if (branches(8u, (s16)m68k.d[0] <= (s16)m68k.d[1], 8u)) return;
    set_word(m68k.d[0], m68k.d[1]);
    gen_native_charge(4u);
}

static void push_right(void)
{
    face(0u);
    set_word(m68k.d[0], sum(2, m68k.d[0], m68k.d[5]));
    if (branches(8u, (s16)m68k.d[0] < (s16)m68k.d[6], 8u)) return;
    set_word(m68k.d[0], difference(2, m68k.d[0], m68k.d[5]));
    if (branches(8u, (s16)m68k.d[0] >= (s16)m68k.d[6], 8u)) return;
    set_word(m68k.d[0], m68k.d[6]);
    gen_native_charge(4u);
}

static void drag_in_air(void)
{
    u32 speed = mine(X_SPEED, 2);
    compare(2, mine(Y_SPEED, 2), FASTEST_DRAG);
    if (branches(16u, m68k.sr & C, 8u)) return;
    set_word(m68k.d[0], speed);
    set_word(m68k.d[1], share_word(shift_right((u32)(s32)(s16)speed, 5u)));
    if (branches(32u, (m68k.d[1] & 0xFFFFu) == 0u, 8u)) return;
    speed = difference(2, speed, m68k.d[1]);
    if (branches(0u, m68k.d[1] & WORD_SIGN, 8u) && speed == 0u) gen_native_charge(6u);
    set_word(m68k.d[0], speed);
    set_mine(X_SPEED, 2, test(2, speed));
    gen_native_charge(26u);
}

static void steer_in_air(void)
{
    u32 pace = gen_load(m68k.a[4] + 2u, 2);
    set_word(m68k.d[6], gen_load(m68k.a[4], 2));
    set_word(m68k.d[5], share_word(sum(2, pace, pace)));
    if (!branches(44u, mine(STATUS, 1) & ROLL_JUMPS, 8u)) {
        set_word(m68k.d[0], mine(X_SPEED, 2));
        gen_native_charge(12u);
        if (!branches(16u, !(gen_load(BUTTONS, 1) & HOLDS_LEFT), 8u)) push_left();
        if (!branches(16u, !(gen_load(BUTTONS, 1) & HOLDS_RIGHT), 8u)) push_right();
        set_mine(X_SPEED, 2, m68k.d[0]);
        gen_native_charge(12u);
    }
    recenter_camera();
    drag_in_air();
}

static void stop_at_side(void)
{
    set_mine(X_POSITION, 2, m68k.d[0]);
    set_mine(X_FRACTION, 2, 0u);
    set_mine(X_SPEED, 2, 0u);
    set_mine(GROUND_SPEED, 2, 0u);
    gen_native_charge(70u);
}

static u32 is_in_level(void)
{
    u32 way = (u32)share((s32)(s16)mine(X_SPEED, 2) * 256), next = mine(X_POSITION, 4) + way, x = next >> 16;
    m68k.d[1] = next << 16 | x;
    m68k.d[0] = way;
    set_word(m68k.d[0], sum(2, gen_load(CAMERA_LEFT, 2), LEFT_MARGIN));
    if (branches(92u, (m68k.d[0] & 0xFFFFu) > x, 8u)) {
        stop_at_side();
    } else {
        set_word(m68k.d[0], sum(2, gen_load(CAMERA_RIGHT, 2), RIGHT_MARGIN));
        if (branches(24u, (m68k.d[0] & 0xFFFFu) <= x, 8u)) stop_at_side();
    }
    if (branches(12u, test(1, gen_load(IGNORES_BOTTOM, 1)), 8u)) return 1u;
    set_word(m68k.d[0], sum(2, gen_load(CAMERA_BOTTOM, 2), SCREEN_HEIGHT));
    compare(2, m68k.d[0], mine(Y_POSITION, 2));
    if (!branches(32u, (s16)m68k.d[0] < (s16)mine(Y_POSITION, 2), 8u)) return 1u;
    m68k.pc = KILL;
    gen_native_charge(12u);
    return 0u;
}

static void take_ground_pace(void)
{
    set_word(m68k.d[0], mine(GROUND_SPEED, 2));
    if (branches(12u, !(m68k.d[0] & WORD_SIGN), 8u)) return;
    set_word(m68k.d[0], difference(2, 0u, m68k.d[0]));
    gen_native_charge(4u);
}

static void start_roll(void)
{
    if (branches(12u, test(1, mine(POWERS, 1)) & BYTE_SIGN, 8u)) return;
    take_ground_pace();
    compare(2, m68k.d[0], LEAST_ROLL);
    if (branches(8u, m68k.sr & C, 8u)) return;
    set_byte(m68k.d[0], test(1, gen_load(BUTTONS, 1) & (HOLDS_LEFT | HOLDS_RIGHT)));
    if (branches(20u, m68k.d[0] & 0xFFu, 8u)) return;
    if (!branches(16u, gen_load(BUTTONS, 1) & HOLDS_DOWN, 8u)) return;
    if (!branches(16u, !(mine(STATUS, 1) & IS_ROLLING), 8u)) {
        set_codes(Z, IS_ROLLING, 0u);
        return;
    }
    set_mine(STATUS, 1, mine(STATUS, 1) | IS_ROLLING);
    set_mine(Y_RADIUS, 1, 14u);
    set_mine(X_RADIUS, 1, 7u);
    set_mine(ANIMATION, 1, ROLLS);
    set_mine(Y_POSITION, 2, sum(2, mine(Y_POSITION, 2), 5u));
    set_word(m68k.d[0], test(2, ROLL_SOUND));
    gen_native_charge(92u);
    call(0x127FCu, PLAY_SOUND);
    if (branches(12u, test(2, mine(GROUND_SPEED, 2)), 8u)) return;
    set_mine(GROUND_SPEED, 2, test(2, STUCK_ROLL));
    gen_native_charge(16u);
}

static void speed_up(void)
{
    set_mine(GROUND_SPEED, 2, sum(2, mine(GROUND_SPEED, 2), share_word(m68k.d[0])));
    gen_native_charge(16u);
}

static u32 is_steep(void)
{
    set_byte(m68k.d[0], sum(1, mine(ANGLE, 1), 0x60u));
    compare(1, m68k.d[0], 0xC0u);
    return !branches(28u, !(m68k.sr & C), 8u);
}

static void find_pull(u32 site, u32 strength, u32 clocks_to_scale)
{
    set_byte(m68k.d[0], test(1, mine(ANGLE, 1)));
    gen_native_charge(12u);
    call(site, COSINE_AND_SINE);
    m68k.d[0] = shift_right((u32)((s16)m68k.d[0] * (s16)strength), 8u);
    gen_native_charge(clocks_to_scale);
}

static void resist_slope(void)
{
    u32 speed = mine(GROUND_SPEED, 2);
    if (!is_steep()) return;
    find_pull(0x12CDEu, 0x20u, 82u);
    if (branches(0u, speed == 0u, 8u)) {
        set_word(m68k.d[1], m68k.d[0]);
        if (!branches(4u, !(m68k.d[1] & WORD_SIGN), 8u)) {
            set_word(m68k.d[1], difference(2, 0u, m68k.d[1]));
            gen_native_charge(4u);
        }
        compare(2, m68k.d[1], LEAST_SLIDE);
        if (branches(8u, m68k.sr & C, 8u)) return;
    } else if (!branches(0u, speed & WORD_SIGN, 8u)) {
        if (branches(4u, !(test(2, m68k.d[0]) & 0xFFFFu), 8u)) return;
    }
    speed_up();
}

static void repel_roll(void)
{
    u32 goes_left = mine(GROUND_SPEED, 2) & WORD_SIGN;
    if (!is_steep()) return;
    find_pull(0x12D26u, 0x50u, 86u);
    gen_native_charge(goes_left ? 10u : 8u);
    if (!branches(4u, (m68k.d[0] & WORD_SIGN) == goes_left, 8u)) {
        m68k.d[0] = shift_right(m68k.d[0], 2u);
        gen_native_charge(12u);
    }
    speed_up();
}

static void slip_off(void)
{
    set_mine(MOVE_LOCK, 2, 30u);
    set_byte(m68k.d[0], sum(1, mine(ANGLE, 1), 0x30u));
    compare(1, m68k.d[0], 0x60u);
    if (!branches(44u, m68k.sr & C, 8u)) {
        set_codes(Z, mine(STATUS, 1) & IN_AIR, 0u);
        set_mine(STATUS, 1, mine(STATUS, 1) | IN_AIR);
    } else if (branches(8u, (m68k.d[0] & 0xFFu) < 0x30u, 8u)) {
        set_mine(GROUND_SPEED, 2, difference(2, mine(GROUND_SPEED, 2), 0x80u));
    } else {
        set_mine(GROUND_SPEED, 2, sum(2, mine(GROUND_SPEED, 2), 0x80u));
    }
    gen_native_charge(20u);
}

static void repel_from_slope(void)
{
    if (branches(16u, test(1, mine(STICKS_TO_CONVEX, 1)), 8u)) return;
    if (branches(12u, test(2, mine(MOVE_LOCK, 2)), 8u)) {
        set_mine(MOVE_LOCK, 2, difference(2, mine(MOVE_LOCK, 2), is_tick() ? 1u : 0u));
        gen_native_charge(16u);
        return;
    }
    set_byte(m68k.d[0], sum(1, mine(ANGLE, 1), 0x18u));
    compare(1, m68k.d[0], 0x30u);
    if (branches(28u, m68k.sr & C, 8u)) return;
    take_ground_pace();
    compare(2, m68k.d[0], LEAST_GRIP);
    if (!branches(8u, !(m68k.sr & C), 8u)) slip_off();
}

static void level_angle(void)
{
    u32 angle = mine(ANGLE, 1), is_left = angle & BYTE_SIGN, step = (u32)share(2);
    set_byte(m68k.d[0], test(1, angle));
    if (branches(12u, angle == 0u, 8u)) return;
    set_byte(m68k.d[0], is_left ? sum(1, angle, step) : difference(1, angle, step));
    gen_native_charge(is_left ? 18u : 10u);
    if (!branches(4u, !(m68k.sr & C), 8u)) {
        m68k.d[0] = 0u;
        gen_native_charge(4u);
    }
    set_mine(ANGLE, 1, test(1, m68k.d[0]));
    gen_native_charge(12u);
}

static void level_flip(void)
{
    u32 flip = mine(FLIP_ANGLE, 1), goes_back = 0u;
    set_byte(m68k.d[0], test(1, flip));
    if (branches(12u, flip == 0u, 8u)) return;
    if (branches(12u, mine(GROUND_SPEED, 2) & WORD_SIGN, 8u)) {
        goes_back = !branches(12u, mine(FLIP_TYPE, 1) & BYTE_SIGN, 8u);
    }
    set_byte(m68k.d[1], (u32)share((s32)mine(FLIP_PACE, 1)));
    set_byte(m68k.d[0], goes_back ? difference(1, flip, m68k.d[1]) : sum(1, flip, m68k.d[1]));
    if (!branches(16u, !(m68k.sr & C), 8u)) {
        set_mine(FLIPS_LEFT, 1, difference(1, mine(FLIPS_LEFT, 1), 1u));
        if (!branches(16u, !(m68k.sr & C), 8u)) {
            set_mine(FLIPS_LEFT, 1, 0u);
            m68k.d[0] = 0u;
            gen_native_charge(20u);
        }
    }
    set_mine(FLIP_ANGLE, 1, test(1, m68k.d[0]));
    gen_native_charge(goes_back ? 12u : 22u);
}

void Sonic_JumpAbilities(void);
void Sonic_TurnSuper(void);

void Sonic_AirAndSlopes(void)
{
    u32 returns = 1u;
    if (m68k.pc == ENTRY_JUMP_ABILITIES) {
        Sonic_JumpAbilities();
        return;
    }
    if (m68k.pc == ENTRY_TURN_SUPER) {
        Sonic_TurnSuper();
        return;
    }
    if (m68k.pc == ENTRY_LEVEL_BOUNDS) returns = is_in_level();
    else if (m68k.pc == ENTRY_START_ROLL) start_roll();
    else if (m68k.pc == ENTRY_SLOPE_RESIST) resist_slope();
    else if (m68k.pc == ENTRY_ROLL_REPEL) repel_roll();
    else if (m68k.pc == ENTRY_SLOPE_REPEL) repel_from_slope();
    else if (m68k.pc == ENTRY_LEVEL_OUT) {
        level_angle();
        level_flip();
    } else steer_in_air();
    if (returns) gen_native_charge(16u);
}
