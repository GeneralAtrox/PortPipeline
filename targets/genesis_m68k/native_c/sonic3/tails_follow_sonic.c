/* Tails follows Sonic: he presses the buttons that Sonic pressed a while ago, and helps himself where that fails */
#include "s3_piece.h"

#define SONIC 0xFFFFB000u
#define BUTTONS 0xFFFFF66Au
#define HUMAN_FRAMES 0xFFFFF702u
#define CPU_STATE 0xFFFFF708u
#define FRAME_COUNT 0xFFFFFE04u
#define TRAIL_INDEX 0xFFFFEE26u
#define POSITION_TRAIL 0xFFFFE500u
#define STATUS_TRAIL 0xFFFFE400u
#define JUMPS_BY_ITSELF 0xFFFFF70Fu

enum { ENTRY_FOLLOW = 0x0149E8, CHECK_DISTANCE = 0x014B8A };
enum { ROUTINE = 5, X_POSITION = 0x10, Y_POSITION = 0x14, GROUND_SPEED = 0x1C, ANIMATION = 0x20 };
enum { STATUS = 0x2A, CONTROL = 0x2E, MOVE_LOCK = 0x32, GRAB = 0x37, SPIN_DASH = 0x3D, DASH_CHARGE = 0x3E };
enum { FACES_LEFT = 1, IN_AIR = 2, IS_ON_OBJECT = 8, IS_PUSHING = 0x20 };
enum { FLIES_IN = 4, FOLLOWS = 6, PANICS = 8, IS_FLOWN = 0x81, TRAIL_STEP = 0x44 };
enum { FLIES = 0x20, DUCKS = 8, DEAD = 6, FAST = 0x400, LAG = 0x20, NEAR = 0x30, TOO_FAR_TO_JUMP = 0x40 };
enum { LEFT = 0x0404, RIGHT = 0x0808, DIRECTIONS = 0x0C0C, HOLDS_JUMP = 0x7000, PRESSES_JUMP = 0x7070, DOWN = 0x0202 };
enum { LEAST_HEIGHT = 0x20, FRAMES_PER_JUMP = 0x40, FRAMES_PER_PANIC = 0x80, FRAMES_PER_REV = 0x20 };

static void press(u32 buttons)
{
    set_word(m68k.d[1], test(2, m68k.d[1] & 0xFFFFu & ~DIRECTIONS | buttons));
    gen_native_charge(16u);
}

static void steer(u32 is_left)
{
    u32 away = m68k.d[2] & 0xFFFFu, wrong_way = is_left ? 0u : FACES_LEFT, place = mine(X_POSITION, 2);
    if (is_left) {
        away = 0u - away & 0xFFFFu;
        set_word(m68k.d[2], away);
        carry(1u);
        gen_native_charge(4u);
    }
    if (!branches(8u, away < NEAR, 8u)) press(is_left ? LEFT : RIGHT);
    if (branches(12u, !mine(GROUND_SPEED, 2), 8u)) return;
    if (branches(16u, (mine(STATUS, 1) & FACES_LEFT) == wrong_way, 8u)) return;
    set_mine(X_POSITION, 2, is_left ? place - 1u : place + 1u);
    carry(is_left ? place == 0u : place == 0xFFFFu);
    gen_native_charge(26u);
}

static void face_as_sonic_did(void)
{
    set_mine(STATUS, 1, mine(STATUS, 1) & ~FACES_LEFT);
    set_byte(m68k.d[0], m68k.d[4] & FACES_LEFT);
    if (branches(32u, !(m68k.d[4] & FACES_LEFT), 8u)) return;
    set_mine(STATUS, 1, mine(STATUS, 1) | FACES_LEFT);
    gen_native_charge(20u);
}

static void look_at_trail(void)
{
    u32 index = gen_load(TRAIL_INDEX, 2), place;
    set_word(m68k.d[0], index);
    set_byte(m68k.d[0], index - TRAIL_STEP);
    carry((index & 0xFFu) < TRAIL_STEP);
    place = (u32)(s32)(s16)m68k.d[0];
    set_word(m68k.d[1], TRAIL_STEP);
    set_word(m68k.d[2], gen_load(POSITION_TRAIL + place, 2));
    if (!branches(76u, gen_load(m68k.a[1] + STATUS, 1) & IS_ON_OBJECT, 8u)
        && !branches(16u, (s16)gen_load(m68k.a[1] + GROUND_SPEED, 2) >= FAST, 8u)) {
        set_word(m68k.d[2], difference(2, m68k.d[2], LAG));
        gen_native_charge(8u);
    }
    set_word(m68k.d[3], gen_load(POSITION_TRAIL + 2u + place, 2));
    m68k.a[2] = STATUS_TRAIL;
    set_word(m68k.d[1], gen_load(STATUS_TRAIL + place, 2));
    set_byte(m68k.d[4], gen_load(STATUS_TRAIL + 2u + place, 1));
    set_word(m68k.d[0], m68k.d[1]);
}

static void go_to_sonic(void)
{
    set_word(m68k.d[2], difference(2, m68k.d[2], mine(X_POSITION, 2)));
    if (branches(12u, !(m68k.d[2] & 0xFFFFu), 8u)) face_as_sonic_did();
    else steer(!branches(0u, !(m68k.d[2] & WORD_SIGN), 8u));
}

static u32 keeps_jumping(void)
{
    test(1, gen_load(JUMPS_BY_ITSELF, 1));
    if (branches(12u, !gen_load(JUMPS_BY_ITSELF, 1), 8u)) return 0u;
    set_word(m68k.d[1], test(2, (m68k.d[1] | HOLDS_JUMP) & 0xFFFFu));
    if (branches(24u, mine(STATUS, 1) & IN_AIR, 8u)) return 1u;
    gen_store(JUMPS_BY_ITSELF, 1, 0u);
    gen_native_charge(16u);
    return 0u;
}

static u32 is_sonic_above(void)
{
    set_word(m68k.d[0], gen_load(FRAME_COUNT, 2) & 0xFFu);
    if (!branches(20u, !(m68k.d[0] & 0xFFFFu), 8u)
        && branches(8u, (m68k.d[2] & 0xFFFFu) >= TOO_FAR_TO_JUMP, 8u)) return 0u;
    set_word(m68k.d[3], difference(2, m68k.d[3], mine(Y_POSITION, 2)));
    if (branches(12u, !(m68k.d[3] & 0xFFFFu), 8u) || branches(0u, !(m68k.d[3] & WORD_SIGN), 8u)) return 0u;
    set_word(m68k.d[3], 0u - m68k.d[3]);
    carry(1u);
    return !branches(12u, (m68k.d[3] & 0xFFFFu) < LEAST_HEIGHT, 8u);
}

static void start_jump(void)
{
    set_byte(m68k.d[0], gen_load(FRAME_COUNT + 1u, 1) & (FRAMES_PER_JUMP - 1u));
    if (branches(20u, m68k.d[0] & 0xFFu, 8u)) return;
    if (branches(16u, mine(ANIMATION, 1) == DUCKS, 8u)) return;
    set_word(m68k.d[1], m68k.d[1] | PRESSES_JUMP);
    gen_store(JUMPS_BY_ITSELF, 1, 1u);
    gen_native_charge(24u);
}

static void choose_buttons(void)
{
    u32 is_stuck;
    look_at_trail();
    is_stuck = !branches(70u, !(mine(STATUS, 1) & IS_PUSHING), 8u)
        && branches(10u, !(m68k.d[4] & IS_PUSHING), 12u);
    if (!is_stuck) {
        go_to_sonic();
        if (!keeps_jumping() && is_sonic_above()) is_stuck = 1u;
    }
    if (is_stuck) start_jump();
    gen_store(BUTTONS, 2, test(2, m68k.d[1] & 0xFFFFu));
    gen_native_charge(12u);
}

static void leave_control_to_player(void)
{
    u32 frames = gen_load(HUMAN_FRAMES, 2);
    test(2, frames);
    if (branches(12u, !frames, 8u)) return;
    gen_store(HUMAN_FRAMES, 2, difference(2, frames, 1u));
    gen_native_charge(16u);
}

static void fly_back(void)
{
    gen_store(CPU_STATE, 2, FLIES_IN);
    set_mine(SPIN_DASH, 1, 0u);
    set_mine(DASH_CHARGE, 2, 0u);
    set_mine(CONTROL, 1, IS_FLOWN);
    set_mine(STATUS, 1, IN_AIR);
    set_mine(ANIMATION, 1, test(1, FLIES));
    gen_native_charge(96u);
}

static void follow(void)
{
    if (!branches(16u, gen_load(SONIC + ROUTINE, 1) < DEAD, 8u)) {
        fly_back();
        return;
    }
    compare(1, gen_load(SONIC + ROUTINE, 1), DEAD);
    call(0x14A16u, CHECK_DISTANCE);
    if (branches(12u, gen_load(HUMAN_FRAMES, 2), 12u) || branches(12u, mine(CONTROL, 1) & BYTE_SIGN, 12u)
        || branches(12u, gen_load(m68k.a[1] + GRAB, 1) & BYTE_SIGN, 12u)) {
        leave_control_to_player();
        return;
    }
    if (!branches(12u, !mine(MOVE_LOCK, 2), 8u) && !branches(12u, mine(GROUND_SPEED, 2), 8u)) {
        gen_store(CPU_STATE, 2, PANICS);
        gen_native_charge(16u);
    }
    choose_buttons();
}

static void calm_down(void)
{
    gen_store(BUTTONS, 2, 0u);
    gen_store(CPU_STATE, 2, test(2, FOLLOWS));
    gen_native_charge(32u);
}

static u32 has_waited(void)
{
    gen_store(BUTTONS, 2, DOWN);
    set_byte(m68k.d[0], test(1, gen_load(FRAME_COUNT + 1u, 1) & (FRAMES_PER_PANIC - 1u)));
    return !(m68k.d[0] & 0xFFu);
}

static void rev_up(void)
{
    if (!branches(36u, !has_waited(), 8u)) {
        calm_down();
        return;
    }
    set_byte(m68k.d[0], test(1, m68k.d[0] & (FRAMES_PER_REV - 1u)));
    if (branches(8u, m68k.d[0] & 0xFFu, 8u)) return;
    gen_store(BUTTONS, 2, test(2, gen_load(BUTTONS, 2) | PRESSES_JUMP));
    gen_native_charge(20u);
}

static void duck(void)
{
    u32 is_right;
    set_word(m68k.d[0], difference(2, mine(X_POSITION, 2), gen_load(m68k.a[1] + X_POSITION, 2)));
    is_right = !(m68k.sr & C);
    set_mine(STATUS, 1, (mine(STATUS, 1) & ~FACES_LEFT) | is_right);
    if (!branches(44u, !is_right, 8u)) gen_native_charge(20u);
    if (branches(36u, has_waited(), 8u)) {
        calm_down();
        return;
    }
    compare(2, mine(ANIMATION, 1) << 8, DUCKS << 8);
    if (branches(16u, mine(ANIMATION, 1) != DUCKS, 8u)) return;
    gen_store(BUTTONS, 2, test(2, DOWN | PRESSES_JUMP));
    gen_native_charge(16u);
}

static void panic(void)
{
    call(0x14BC6u, CHECK_DISTANCE);
    if (branches(12u, test(2, gen_load(HUMAN_FRAMES, 2)), 12u)) return;
    if (branches(12u, test(2, mine(MOVE_LOCK, 2)), 8u)) return;
    if (branches(12u, mine(SPIN_DASH, 1), 8u)) {
        rev_up();
        return;
    }
    if (branches(12u, test(2, mine(GROUND_SPEED, 2)), 8u)) return;
    duck();
}

void Tails_FollowSonic(void)
{
    if (m68k.pc == ENTRY_FOLLOW) follow();
    else panic();
    gen_native_charge(16u);
}
