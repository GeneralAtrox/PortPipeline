/* Tails carries Sonic at the start of some acts and where he is called, and flies alone in the scenes between them */
#include "s3_piece.h"

#define SONIC 0xFFFFB000u
#define PARTNER_BUTTONS 0xFFFFF604u
#define BUTTONS 0xFFFFF66Au
#define HUMAN_FRAMES 0xFFFFF702u
#define CPU_STATE 0xFFFFF708u
#define FLIGHT_COUNT 0xFFFFF70Eu
#define CARRIES_SONIC 0xFFFFF73Eu
#define FRAME_COUNT 0xFFFFFE04u
#define IS_COMPETITION 0xFFFFFF08u
#define is_seen(object) (gen_load((object) + RENDER_FLAGS, 1) & 0x80u)
#define CAMERA_Y 0xFFFFEE7Cu
#define LEAP_X 0xFFFFFA92u
#define LEAP_Y 0xFFFFFA94u
#define HAS_AIMED 0xFFFFFAACu

enum { ENTRY_PICK_UP = 0x014C48, ENTRY_CARRY = 0x014C80, ENTRY_WAIT = 0x014D10, ENTRY_IDLE = 0x014D4C, ENTRY_LIFT = 0x014D54 };
enum { ENTRY_LIFTING = 0x014D8C, ENTRY_TRANSPORT = 0x014DD2, ENTRY_TAKE_OFF = 0x014E78, ENTRY_RISE = 0x014EA2 };
enum { ENTRY_HOVER = 0x014EDA, ENTRY_FLY_RIGHT = 0x014EE2 };
enum { HOLD_SONIC = 0x015040, GRAB_SONIC = 0x015202 };
enum { RENDER_FLAGS = 4, ART = 0xA, X_POSITION = 0x10, Y_POSITION = 0x14, X_SPEED = 0x18, Y_SPEED = 0x1A, GROUND_SPEED = 0x1C };
enum { ANIMATION = 0x20, FLIGHT_TIME = 0x25, STATUS = 0x2A, CONTROL = 0x2E, FLIGHT = 0x2F, MOVE_LOCK = 0x32, TOP_SOLID = 0x46 };
enum { LEFT_SOLID = 0x47, FACES_LEFT = 1, IN_AIR = 2, HIGH_ART = 0x8000 };
enum { FOLLOWS = 6, WAITS_AWAY = 0xA, CARRIES = 0xE, IS_IDLE = 0x10, LIFTS = 0x16, TRANSPORTS = 0x18, RISES = 0x1C, HOVERS = 0x1E };
enum { FLIES_RIGHT = 0x22, FAR_AWAY = 0x7F00, FLIGHT_FRAMES = 0xF0, FAST_FALL = 0x300, FALL = 0x200, TURN_HEIGHT = 0x90 };
enum { RIGHT = 0x0808, JUMP = 0x7070, JUMP_AND_RIGHT = 0x7878, HOLDS_UP = 1, HOLDS_DOWN = 2, SIDES = 0xC };

static void start_flying(u32 speed)
{
    set_mine(FLIGHT, 1, 1u);
    set_mine(FLIGHT_TIME, 1, FLIGHT_FRAMES);
    set_mine(STATUS, 1, IN_AIR);
    set_mine(X_SPEED, 2, speed);
    set_mine(Y_SPEED, 2, 0u);
    set_mine(GROUND_SPEED, 2, 0u);
    gen_native_charge(96u);
}

static void pick_up(u32 site, u32 next_state)
{
    m68k.a[1] = SONIC;
    test(2, 0u);
    gen_native_charge(8u);
    call(site, GRAB_SONIC);
    gen_native_charge(32u);
    gen_store(CARRIES_SONIC, 1, 1u);
    gen_store(CPU_STATE, 2, next_state);
}

static void press(u32 buttons)
{
    gen_store(BUTTONS, 2, test(2, gen_load(BUTTONS, 2) | buttons));
    gen_native_charge(20u);
}

static void press_at_times(u32 frames, u32 buttons)
{
    gen_store(BUTTONS, 2, 0u);
    set_byte(m68k.d[0], test(1, gen_load(FRAME_COUNT + 1u, 1) & (frames - 1u)));
    if (!branches(36u, m68k.d[0] & 0xFFu, 8u)) press(buttons);
}

static void hold_sonic(void)
{
    m68k.a[2] = CARRIES_SONIC;
    m68k.a[1] = SONIC;
    set_word(m68k.d[0], test(2, gen_load(PARTNER_BUTTONS, 2)));
    gen_native_charge(38u);
    m68k.pc = HOLD_SONIC;
}

static void take_human_time(void)
{
    gen_store(HUMAN_FRAMES, 2, 0u);
    gen_native_charge(16u);
}

static void fill_flight_time(void)
{
    set_mine(FLIGHT_TIME, 1, test(1, FLIGHT_FRAMES));
    gen_native_charge(16u);
}

static void land(void)
{
    gen_store(CPU_STATE, 2, FOLLOWS);
    set_mine(CONTROL, 1, 0u);
    set_mine(ANIMATION, 1, 0u);
    set_mine(X_SPEED, 2, 0u);
    set_mine(Y_SPEED, 2, 0u);
    set_mine(GROUND_SPEED, 2, 0u);
    set_mine(STATUS, 1, IN_AIR);
    set_mine(MOVE_LOCK, 2, 0u);
    set_mine(ART, 2, test(2, mine(ART, 2) & ~HIGH_ART));
    gen_native_charge(148u);
}

static void land_as_sonic(void)
{
    land();
    if (!branches(12u, !(gen_load(SONIC + ART, 1) & BYTE_SIGN), 8u)) {
        set_mine(ART, 2, mine(ART, 2) | HIGH_ART);
        gen_native_charge(20u);
    }
    set_mine(TOP_SOLID, 1, gen_load(SONIC + TOP_SOLID, 1));
    set_mine(LEFT_SOLID, 1, gen_load(SONIC + LEFT_SOLID, 1));
    if (branches(56u, gen_load(IS_COMPETITION, 2) != 1u, 8u)) return;
    gen_store(CPU_STATE, 2, IS_IDLE);
    gen_native_charge(16u);
}

static void carry_right(void)
{
    take_human_time();
    press_at_times(0x20u, RIGHT);
    if (!branches(16u, gen_load(SONIC + STATUS, 1) & IN_AIR, 8u)) land_as_sonic();
    hold_sonic();
}

static void wait_away(void)
{
    take_human_time();
    fill_flight_time();
    press_at_times(0x10u, JUMP_AND_RIGHT);
    test(1, mine(RENDER_FLAGS, 1));
    if (branches(12u, is_seen(m68k.a[0]), 8u)) return;
    set_mine(X_POSITION, 2, FAR_AWAY);
    set_mine(Y_POSITION, 2, 0u);
    gen_store(CPU_STATE, 2, test(2, WAITS_AWAY));
    gen_native_charge(48u);
}

static void rise(u32 next_state)
{
    u32 height;
    take_human_time();
    fill_flight_time();
    press_at_times(8u, JUMP);
    height = gen_load(CAMERA_Y, 2) + TURN_HEIGHT;
    set_word(m68k.d[0], height);
    carry(height >> 16);
    compare(2, height & 0xFFFFu, mine(Y_POSITION, 2));
    if (branches(32u, (height & 0xFFFFu) < mine(Y_POSITION, 2), 8u)) return;
    gen_store(CPU_STATE, 2, test(2, next_state));
    gen_native_charge(16u);
}

static u32 counts_to(u32 limit)
{
    u32 count = gen_load(FLIGHT_COUNT, 1) + 1u;
    gen_store(FLIGHT_COUNT, 1, count);
    carry(count >> 8);
    if (branches(32u, (count & 0xFFu) < limit, 8u)) return 0u;
    gen_store(FLIGHT_COUNT, 1, 0u);
    gen_native_charge(16u);
    return 1u;
}

static void aim(void)
{
    u32 height = gen_load(SONIC + Y_POSITION, 2) - mine(Y_POSITION, 2);
    u32 way = gen_load(SONIC + X_POSITION, 2) - mine(X_POSITION, 2), is_down, is_right;
    gen_store(HAS_AIMED, 1, 0xFFu);
    is_down = branches(40u, !(height & WORD_SIGN), 12u);
    is_right = branches(62u, !(way & WORD_SIGN), 12u);
    height = (is_down ? height : 0u - height) & 0xFFFFu;
    way = (is_right ? way : 0u - way) & 0xFFFFu;
    set_word(m68k.d[2], height >> 3);
    gen_store(LEAP_Y, 2, (height >> 2) + (height >> 3));
    set_word(m68k.d[1], way >> 2);
    gen_store(LEAP_X, 2, way >> 2);
    carry(way >> 1 & 1u);
    gen_native_charge(32u);
}

static void leap(void)
{
    u32 is_left, all;
    gen_store(BUTTONS, 2, 0u);
    set_word(m68k.d[0], mine(X_POSITION, 2));
    set_word(m68k.d[1], mine(Y_POSITION, 2) - 0x10u);
    set_word(m68k.d[2], gen_load(LEAP_X, 2));
    is_left = !branches(100u, (m68k.d[0] & 0xFFFFu) < gen_load(SONIC + X_POSITION, 2), 32u);
    set_mine(STATUS, 1, (mine(STATUS, 1) & ~FACES_LEFT) | is_left);
    if (is_left) set_word(m68k.d[2], 0u - m68k.d[2]);
    all = mine(X_SPEED, 2) + (m68k.d[2] & 0xFFFFu);
    set_mine(X_SPEED, 2, all);
    carry(all >> 16);
    if (branches(28u, (m68k.d[1] & 0xFFFFu) >= gen_load(SONIC + Y_POSITION, 2), 8u)) return;
    set_word(m68k.d[2], gen_load(LEAP_Y, 2));
    all = mine(Y_SPEED, 2) + (m68k.d[2] & 0xFFFFu);
    set_mine(Y_SPEED, 2, all);
    carry(all >> 16);
    gen_native_charge(50u);
}

static void follow_falling_sonic(void)
{
    if (branches(12u, gen_load(HAS_AIMED, 1), 8u)) {
        leap();
        return;
    }
    if (branches(20u, !is_seen(SONIC), 8u)) {
        aim();
        return;
    }
    if (branches(12u, gen_load(HUMAN_FRAMES, 2), 12u)) return;
    if (branches(16u, (s16)gen_load(SONIC + Y_SPEED, 2) >= FAST_FALL, 8u)) {
        aim();
        return;
    }
    set_mine(X_SPEED, 2, 0u);
    gen_store(BUTTONS, 2, 0u);
    gen_native_charge(42u);
    if (branches(16u, (s16)mine(Y_SPEED, 2) >= FALL, 8u) || counts_to(0x58u)) press(JUMP);
}

static void press_and_skip(void)
{
    press(JUMP);
    gen_native_charge(10u);
}

static void fly_at_command(void)
{
    u32 pad = gen_load(PARTNER_BUTTONS, 1);
    gen_store(HAS_AIMED, 1, 0u);
    if (!branches(32u, !(pad & HOLDS_DOWN), 8u)) {
        if (counts_to(0xC0u)) press_and_skip();
    } else if (!branches(16u, !(pad & HOLDS_UP), 8u)) {
        if (counts_to(0x20u)) press_and_skip();
    } else if (counts_to(0x58u)) press(JUMP);
    set_byte(m68k.d[0], (pad & SIDES) | gen_load(BUTTONS, 1));
    gen_store(BUTTONS, 1, m68k.d[0]);
    gen_native_charge(44u);
}

static void transport(void)
{
    fill_flight_time();
    if (!branches(12u, !gen_load(HUMAN_FRAMES, 2), 8u)) {
        if (!branches(12u, gen_load(CARRIES_SONIC, 1), 12u)) {
            gen_native_charge(10u);
            follow_falling_sonic();
        }
    } else {
        gen_store(BUTTONS, 2, 0u);
        gen_native_charge(16u);
        if (branches(12u, !gen_load(CARRIES_SONIC, 1), 12u)) follow_falling_sonic();
        else fly_at_command();
    }
    hold_sonic();
}

static void fly_right(void)
{
    take_human_time();
    press_at_times(0x20u, RIGHT);
    set_codes(Z, 1u, 0u);
    if (!branches(16u, mine(STATUS, 1) & IN_AIR, 8u)) land();
}

static u32 carries(void)
{
    if (m68k.pc == ENTRY_PICK_UP || m68k.pc == ENTRY_CARRY) {
        if (m68k.pc == ENTRY_PICK_UP) {
            start_flying(0x100u);
            pick_up(0x14C70u, CARRIES);
        }
        carry_right();
        return 1u;
    }
    if (m68k.pc == ENTRY_LIFT || m68k.pc == ENTRY_LIFTING) {
        if (m68k.pc == ENTRY_LIFT) {
            start_flying(0u);
            pick_up(0x14D7Cu, LIFTS);
        }
        rise(TRANSPORTS);
        hold_sonic();
        return 1u;
    }
    if (m68k.pc != ENTRY_TRANSPORT) return 0u;
    transport();
    return 1u;
}

static void fly_alone(void)
{
    switch (m68k.pc) {
    case ENTRY_WAIT:
        wait_away();
        break;
    case ENTRY_IDLE:
        gen_store(BUTTONS, 2, test(2, 0u));
        gen_native_charge(16u);
        break;
    case ENTRY_HOVER:
        fill_flight_time();
        break;
    case ENTRY_TAKE_OFF:
    case ENTRY_RISE:
        if (m68k.pc == ENTRY_TAKE_OFF) {
            start_flying(0u);
            gen_store(CPU_STATE, 2, RISES);
            gen_native_charge(16u);
        }
        rise(HOVERS);
        break;
    default:
        if (m68k.pc == ENTRY_FLY_RIGHT) {
            start_flying(0x100u);
            gen_store(CPU_STATE, 2, FLIES_RIGHT);
            gen_native_charge(16u);
        }
        fly_right();
    }
}

void Tails_CarryControl(void)
{
    if (carries()) return;
    fly_alone();
    gen_native_charge(16u);
}
