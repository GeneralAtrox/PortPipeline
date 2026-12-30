/* Sonic hangs from Tails' hands: he is caught, carried along, lets go with a jump, or bumps into something */
#include "s3_piece.h"

#define SONIC 0xFFFFB000u
#define CARRIED_X_SPEED 0xFFFFF744u
#define CARRIED_Y_SPEED 0xFFFFF74Cu
#define DEBUG_MODE 0xFFFFFE08u
#define SWING_FRAMES 0x00015190u
#define sonic(offset, size) gen_load(m68k.a[1] + (offset), size)
#define set_sonic(offset, size, value) gen_store(m68k.a[1] + (offset), size, value)
#define wait_frames() gen_load(m68k.a[2] + 1u, 1)

enum { ENTRY_GRAB = 0x015202, PLAY_SOUND = 0x00160A, SONIC_COLLISION = 0x012E12, LOAD_SONIC_ART = 0x013A82 };
enum { RENDER_FLAGS = 4, ROUTINE = 5, X_POSITION = 0x10, Y_POSITION = 0x14, X_SPEED = 0x18, Y_SPEED = 0x1A, GROUND_SPEED = 0x1C };
enum { Y_RADIUS = 0x1E, X_RADIUS = 0x1F, ANIMATION = 0x20, FRAME = 0x22, STEP = 0x23, FRAME_TIMER = 0x24, ANGLE = 0x26 };
enum { STATUS = 0x2A, CONTROL = 0x2E, SPIN_DASH = 0x3D, IS_JUMPING = 0x40, FACES_LEFT = 1, IN_AIR = 2, IS_ROLLING = 4 };
enum { FLIPS = 3, ROLL_JUMPS = 0x10, HURT = 4, ARM_LENGTH = 0x1C, REACH = 0x20, IS_CARRIED = 0x22, ROLLS = 2, IS_HELD = 3 };
enum { JUMP_BUTTONS = 0x70, DIRECTIONS = 0xF00, LEFT = 0x400, RIGHT = 0x800, LEAP_SPEED = 0x200, LEAP = 0x380, GRAB_SOUND = 0x4A };
enum { SHORT_WAIT = 0x12, LONG_WAIT = 0x3C, FRAMES_PER_SWING = 11, SCRIPT_END = 0xFF, SAVED_REGISTERS = 60 };

static void move_to_hands(void)
{
    u32 height = mine(Y_POSITION, 2) + ARM_LENGTH;
    set_sonic(X_POSITION, 2, mine(X_POSITION, 2));
    set_sonic(Y_POSITION, 2, height);
    carry(height >> 16);
}

static void face_as_tails(void)
{
    u32 side;
    set_sonic(STATUS, 1, sonic(STATUS, 1) & ~FACES_LEFT);
    side = mine(STATUS, 1) & FACES_LEFT;
    set_byte(m68k.d[0], side);
    set_sonic(RENDER_FLAGS, 1, (sonic(RENDER_FLAGS, 1) & ~FLIPS) | side);
    set_sonic(STATUS, 1, sonic(STATUS, 1) | side);
}

static void share_speed(u32 object)
{
    gen_store(object + X_SPEED, 2, mine(X_SPEED, 2));
    gen_store(object + Y_SPEED, 2, mine(Y_SPEED, 2));
    gen_store(CARRIED_X_SPEED, 2, mine(X_SPEED, 2));
    gen_store(CARRIED_Y_SPEED, 2, test(2, mine(Y_SPEED, 2)));
}

static void grab(void)
{
    set_sonic(X_SPEED, 4, 0u);
    set_sonic(GROUND_SPEED, 2, 0u);
    set_sonic(ANGLE, 2, 0u);
    move_to_hands();
    set_sonic(ANIMATION, 2, IS_CARRIED << 8);
    set_sonic(FRAME_TIMER, 1, 0u);
    set_sonic(STEP, 1, 0u);
    set_sonic(CONTROL, 1, IS_HELD);
    set_sonic(STATUS, 1, (sonic(STATUS, 1) | IN_AIR) & ~ROLL_JUMPS);
    set_sonic(SPIN_DASH, 1, 0u);
    face_as_tails();
    share_speed(m68k.a[1]);
    gen_native_charge(432u);
}

static u32 is_in_reach(void)
{
    u32 way = (sonic(X_POSITION, 2) - mine(X_POSITION, 2) & 0xFFFFu) + REACH / 2u;
    set_word(m68k.d[0], way);
    carry(way >> 16);
    compare(2, m68k.d[0] & 0xFFFFu, REACH);
    if (branches(40u, (m68k.d[0] & 0xFFFFu) >= REACH, 12u)) return 0u;
    set_word(m68k.d[1], difference(2, sonic(Y_POSITION, 2) - mine(Y_POSITION, 2), REACH));
    compare(2, m68k.d[1] & 0xFFFFu, REACH / 2u);
    return !branches(40u, (m68k.d[1] & 0xFFFFu) >= REACH / 2u, 12u);
}

static u32 can_be_held(void)
{
    if (branches(12u, test(1, sonic(CONTROL, 1)), 8u)) return 0u;
    compare(2, sonic(ROUTINE, 1) << 8, HURT << 8);
    if (branches(16u, sonic(ROUTINE, 1) >= HURT, 8u)) return 0u;
    if (branches(12u, test(2, gen_load(DEBUG_MODE, 2)), 8u)) return 0u;
    return !branches(12u, test(1, sonic(SPIN_DASH, 1)), 8u);
}

static u32 has_to_wait(void)
{
    u32 frames = wait_frames();
    if (branches(12u, !frames, 8u)) return 0u;
    if (!is_tick()) return 1u;
    gen_store(m68k.a[2] + 1u, 1, difference(2, frames << 8, 1u << 8) >> 8);
    return branches(16u, frames != 1u, 12u);
}

static void try_to_grab(void)
{
    if (has_to_wait() || !is_in_reach() || !can_be_held()) return;
    enter(0x151F4u);
    grab();
    leave();
    m68k.d[0] = test(1, GRAB_SOUND);
    gen_native_charge(22u);
    call(0x151F6u, PLAY_SOUND);
    gen_native_charge(12u);
    gen_store(m68k.a[2], 1, test(1, 1u));
}

static void let_go(void)
{
    gen_store(m68k.a[2], 1, 0u);
    gen_store(m68k.a[2] + 1u, 1, test(1, LONG_WAIT));
    gen_native_charge(28u);
}

static void drop(void)
{
    set_sonic(CONTROL, 1, 0u);
    gen_native_charge(16u);
    let_go();
}

static void stop_jump(void)
{
    set_sonic(IS_JUMPING, 1, 0u);
    gen_native_charge(16u);
    drop();
}

static void bump(void)
{
    set_sonic(Y_SPEED, 2, 0u - 0x100u);
    gen_native_charge(16u);
    stop_jump();
}

static void jump_off(void)
{
    u32 buttons = m68k.d[0] & DIRECTIONS;
    set_word(m68k.d[0], buttons);
    set_sonic(CONTROL, 1, 0u);
    gen_store(m68k.a[2], 1, 0u);
    gen_store(m68k.a[2] + 1u, 1, buttons ? LONG_WAIT : SHORT_WAIT);
    gen_native_charge(buttons ? 80u : 62u);
    if (!branches(10u, !(buttons & LEFT), 8u)) {
        set_sonic(X_SPEED, 2, 0u - LEAP_SPEED);
        gen_native_charge(16u);
    }
    if (!branches(10u, !(buttons & RIGHT), 8u)) {
        set_sonic(X_SPEED, 2, LEAP_SPEED);
        gen_native_charge(16u);
    }
    set_sonic(Y_SPEED, 2, 0u - LEAP);
    set_sonic(IS_JUMPING, 1, 1u);
    set_sonic(Y_RADIUS, 1, 14u);
    set_sonic(X_RADIUS, 1, 7u);
    set_sonic(ANIMATION, 1, ROLLS);
    test(1, sonic(STATUS, 1) & ROLL_JUMPS);
    set_codes(N, 1u, 0u);
    set_sonic(STATUS, 1, (sonic(STATUS, 1) | IN_AIR | IS_ROLLING) & ~ROLL_JUMPS);
    gen_native_charge(140u);
}

static void swing(void)
{
    u32 chain = m68k.a[2], step = sonic(STEP, 1), frame = gen_load(SWING_FRAMES + step, 1), is_over = frame == SCRIPT_END;
    set_sonic(FRAME_TIMER, 1, FRAMES_PER_SWING);
    set_sonic(STEP, 1, is_over ? 0u : step + 1u);
    if (is_over) frame = gen_load(SWING_FRAMES, 1);
    carry(step == 0xFFu);
    m68k.d[1] = step;
    set_sonic(FRAME, 1, frame);
    m68k.d[0] = test(1, frame);
    push_long(test(4, chain));
    gen_native_charge(is_over ? 146u : 120u);
    call(0x1515Eu, LOAD_SONIC_ART);
    leave();
    m68k.a[2] = chain;
    gen_native_charge(12u);
}

static void carry_sonic(void)
{
    u32 registers[15], number, timer;
    move_to_hands();
    face_as_tails();
    timer = sonic(FRAME_TIMER, 1);
    if (is_tick()) set_sonic(FRAME_TIMER, 1, timer - 1u);
    carry(timer == 0u);
    if (!branches(168u, !is_tick() || !((timer - 1u) & 0x80u), 8u)) swing();
    share_speed(SONIC);
    for (number = 0u; number < 8u; number++) registers[number] = m68k.d[number];
    for (number = 0u; number < 7u; number++) registers[8u + number] = m68k.a[number];
    m68k.a[0] = SONIC;
    for (number = 15u; number--;) push_long(registers[number]);
    gen_native_charge(216u);
    call(0x15186u, SONIC_COLLISION);
    m68k.a[7] += SAVED_REGISTERS;
    gen_native_charge(132u);
    for (number = 0u; number < 8u; number++) m68k.d[number] = registers[number];
    for (number = 0u; number < 7u; number++) m68k.a[number] = registers[8u + number];
}

static void hold(void)
{
    if (branches(8u, !gen_load(m68k.a[2], 1), 12u)) {
        try_to_grab();
        return;
    }
    if (branches(16u, sonic(ROUTINE, 1) >= HURT, 12u)) {
        drop();
        return;
    }
    if (branches(16u, !(sonic(STATUS, 1) & IN_AIR), 12u)) {
        bump();
        return;
    }
    set_word(m68k.d[1], gen_load(CARRIED_X_SPEED, 2));
    if (branches(24u, (m68k.d[1] & 0xFFFFu) != sonic(X_SPEED, 2), 8u)) {
        bump();
        return;
    }
    set_word(m68k.d[1], gen_load(CARRIED_Y_SPEED, 2));
    if (branches(24u, (m68k.d[1] & 0xFFFFu) != sonic(Y_SPEED, 2), 8u)) {
        stop_jump();
        return;
    }
    if (branches(12u, sonic(CONTROL, 1) & 0x80u, 8u)) {
        let_go();
        return;
    }
    set_byte(m68k.d[0], m68k.d[0] & JUMP_BUTTONS);
    if (branches(8u, !(m68k.d[0] & JUMP_BUTTONS), 12u)) carry_sonic();
    else jump_off();
}

void Tails_HoldSonic(void)
{
    if (m68k.pc == ENTRY_GRAB) {
        grab();
        return;
    }
    hold();
    gen_native_charge(16u);
}
