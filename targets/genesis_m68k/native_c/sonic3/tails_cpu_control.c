/* The computer plays Tails: the start of a level, the wait out of sight, and the flight back to Sonic */
#include "s3_piece.h"

#define SONIC 0xFFFFB000u
#define PARTNER_PAD 0xFFFFF606u
#define BUTTONS 0xFFFFF66Au
#define HUMAN_FRAMES 0xFFFFF702u
#define FRAMES_AWAY 0xFFFFF704u
#define CPU_STATE 0xFFFFF708u
#define TARGET_X 0xFFFFF70Au
#define TARGET_Y 0xFFFFF70Cu
#define SKIPS_INTRO 0xFFFFF746u
#define FRAME_COUNT 0xFFFFFE04u
#define LEVEL_AND_ACT 0xFFFFFE10u
#define TRAIL_INDEX 0xFFFFEE26u
#define POSITION_TRAIL 0xFFFFE500u
#define STATUS_TRAIL 0xFFFFE400u
#define is_seen(object) (gen_load((object) + RENDER_FLAGS, 1) & 0x80u)
#define STATES 0x000146FEu

enum { START = 0x014722, WAIT = 0x0147DA, FLY_IN = 0x0148A2, RESET = 0x014B58, ANIMATE_FLIGHT = 0x0154C4 };
enum { ENTRY = 0x0146DE, FOLLOW = 0x0149E8, PANIC = 0x014BC6, CHECK_DISTANCE = 0x014B8A, STAND_BY = 0x014C46 };
enum { HOLD_SONIC = 0x015040, GRAB_SONIC = 0x015202 };
enum { RENDER_FLAGS = 4, PRIORITY = 8, ART = 0xA, X_POSITION = 0x10, Y_POSITION = 0x14, X_SPEED = 0x18 };
enum { Y_SPEED = 0x1A, GROUND_SPEED = 0x1C, ANIMATION = 0x20, FLIGHT_TIME = 0x25, STATUS = 0x2A, FLIP_TYPE = 0x2D };
enum { AIR_LEFT = 0x2C, CONTROL = 0x2E, FLIGHT = 0x2F, MOVE_LOCK = 0x32, TOP_SOLID = 0x46, LEFT_SOLID = 0x47 };
enum { FACES_LEFT = 1, IN_AIR = 2, IS_UNDER_WATER = 0x40, HIGH_ART = 0x8000 };
enum { NO_FLYING_IN = 0x92, FLIGHT_FRAMES = 0xF0, FULL_AIR = 0x1E, IS_FLOWN = 0x81, IS_FLOWN_AND_CARRIES = 0x83 };
enum { WAITS = 2, FLIES_IN = 4, FOLLOWS = 6, CARRIES_FIRST = 0xA, STANDS_BY = 0xC, TRAIL_STEP = 0x44, MOST_AWAY = 300 };
enum { FIRST_LEVEL = 0, SECOND_LEVEL = 0x100, THIRD_LEVEL = 0x200, FOURTH_LEVEL = 0x300, SIXTH_LEVEL = 0x500, SEVENTH_LEVEL = 0x600 };
enum { HUMAN_TIME = 600, ANY_BUTTON = 0x7F, CALLING_BUTTONS = 0xF0, START_HEIGHT = 0xC0, FASTEST_STEP = 12 };

static void animate_flight(u32 site)
{
    set_mine(FLIGHT_TIME, 1, FLIGHT_FRAMES);
    gen_native_charge(16u);
    call(site, ANIMATE_FLIGHT);
}

static void start_carrying(u32 site)
{
    test(2, 0u);
    call(site, RESET);
    gen_native_charge(32u);
    gen_store(CPU_STATE, 2, CARRIES_FIRST);
    set_mine(CONTROL, 1, test(1, IS_FLOWN_AND_CARRIES));
}

static void stand_by(void)
{
    gen_store(HUMAN_FRAMES, 2, 0u);
    gen_store(FRAMES_AWAY, 2, 0u);
    set_mine(STATUS, 1, IN_AIR);
    set_mine(X_POSITION, 2, 0x18u);
    set_mine(Y_POSITION, 2, 0x600u);
    gen_store(CPU_STATE, 2, test(2, STANDS_BY));
    gen_native_charge(96u);
}

static void stop(void)
{
    set_mine(ANIMATION, 1, 0u);
    set_mine(X_SPEED, 2, 0u);
    set_mine(Y_SPEED, 2, 0u);
    set_mine(GROUND_SPEED, 2, 0u);
    gen_native_charge(64u);
}

static void start_level(void)
{
    u32 level = gen_load(LEVEL_AND_ACT, 2), is_kept;
    if (!branches(12u, gen_load(SKIPS_INTRO, 1), 12u)) {
        if (!branches(16u, level != FIRST_LEVEL, 8u)) {
            start_carrying(0x14732u);
            return;
        }
        is_kept = branches(16u, level == SECOND_LEVEL, 12u) || branches(16u, level == THIRD_LEVEL, 12u);
        if (!is_kept) {
            if (!branches(16u, level != FOURTH_LEVEL, 8u)) {
                stand_by();
                return;
            }
            if (!branches(16u, level != SIXTH_LEVEL, 8u)) {
                start_carrying(0x1478Eu);
                return;
            }
            is_kept = branches(16u, level == SEVENTH_LEVEL, 8u);
        }
    } else is_kept = 0u;
    if (!is_kept) {
        stop();
        set_mine(STATUS, 1, 0u);
        gen_native_charge(16u);
    }
    gen_store(CPU_STATE, 2, FOLLOWS);
    set_mine(CONTROL, 1, 0u);
    gen_store(FRAMES_AWAY, 2, test(2, 0u));
    gen_native_charge(48u);
}

static u32 stays_away(void)
{
    set_byte(m68k.d[0], gen_load(BUTTONS, 1) & CALLING_BUTTONS);
    if (branches(20u, gen_load(BUTTONS, 1) & CALLING_BUTTONS, 8u)) return 0u;
    set_word(m68k.d[0], test(2, gen_load(FRAME_COUNT, 2) & 0x3Fu));
    if (branches(20u, gen_load(FRAME_COUNT, 2) & 0x3Fu, 12u)) return 1u;
    if (branches(12u, test(1, gen_load(m68k.a[1] + CONTROL, 1)), 12u)) return 1u;
    set_byte(m68k.d[0], test(1, gen_load(m68k.a[1] + STATUS, 1) & NO_FLYING_IN));
    return branches(20u, m68k.d[0] & 0xFFu, 12u);
}

static void forget(u32 first, u32 last)
{
    for (; first <= last; first++) set_mine(first, 1, 0u);
}

static void wait_to_fly_in(void)
{
    u32 height = gen_load(m68k.a[1] + Y_POSITION, 2);
    if (stays_away()) return;
    gen_store(CPU_STATE, 2, FLIES_IN);
    set_mine(X_POSITION, 2, gen_load(m68k.a[1] + X_POSITION, 2));
    gen_store(TARGET_X, 2, gen_load(m68k.a[1] + X_POSITION, 2));
    gen_store(TARGET_Y, 2, height);
    set_mine(Y_POSITION, 2, height - START_HEIGHT);
    carry(height < START_HEIGHT);
    set_mine(ART, 2, mine(ART, 2) | HIGH_ART);
    set_mine(PRIORITY, 2, 0x100u);
    m68k.d[0] = 0u;
    forget(X_SPEED, GROUND_SPEED + 1u);
    forget(FLIP_TYPE, FLIP_TYPE);
    forget(FLIGHT, 0x37u);
    forget(0x39u, 0x41u);
    set_mine(STATUS, 1, IN_AIR);
    set_mine(AIR_LEFT, 1, FULL_AIR);
    set_mine(CONTROL, 1, IS_FLOWN);
    test(1, FLIGHT_FRAMES);
    gen_native_charge(424u);
    animate_flight(0x1489Cu);
}

static u32 is_lost(void)
{
    u32 frames = gen_load(FRAMES_AWAY, 2) + (is_tick() ? 1u : 0u);
    if (branches(12u, is_seen(m68k.a[0]), 8u)) {
        set_mine(STATUS, 1, test(1, mine(STATUS, 1) | IN_AIR));
        gen_native_charge(20u);
        animate_flight(0x148F0u);
        gen_native_charge(16u);
        gen_store(FRAMES_AWAY, 2, 0u);
        return 0u;
    }
    gen_store(FRAMES_AWAY, 2, frames);
    if (branches(32u, (frames & 0xFFFFu) < MOST_AWAY, 8u)) return 0u;
    gen_store(FRAMES_AWAY, 2, 0u);
    gen_store(CPU_STATE, 2, WAITS);
    set_mine(CONTROL, 1, IS_FLOWN);
    set_mine(STATUS, 1, IN_AIR);
    set_mine(X_POSITION, 2, 0u);
    set_mine(Y_POSITION, 2, 0u);
    carry(0u);
    test(1, FLIGHT_FRAMES);
    gen_native_charge(96u);
    animate_flight(0x148DEu);
    return 1u;
}

static void find_step(u32 is_right)
{
    u32 away = is_right ? m68k.d[0] & 0xFFFFu : 0u - m68k.d[0] & 0xFFFFu, step = away >> 4;
    u32 speed = gen_load(m68k.a[1] + X_SPEED, 1);
    gen_native_charge(is_right ? 10u : 12u);
    set_word(m68k.d[2], step);
    if (!branches(22u, step < FASTEST_STEP, 8u)) {
        m68k.d[2] = FASTEST_STEP;
        gen_native_charge(4u);
    }
    set_byte(m68k.d[1], speed & BYTE_SIGN ? 0u - speed : speed);
    gen_native_charge(speed & BYTE_SIGN ? 24u : 22u);
    set_byte(m68k.d[2], m68k.d[2] + m68k.d[1]);
    set_word(m68k.d[2], m68k.d[2] + 1u);
    set_word(m68k.d[2], share_word(m68k.d[2]));
    set_word(m68k.d[0], away);
}

static void approach_x(void)
{
    u32 is_right, passes;
    set_word(m68k.d[0], mine(X_POSITION, 2) - gen_load(TARGET_X, 2));
    if (branches(24u, !(m68k.d[0] & 0xFFFFu), 8u)) return;
    is_right = !(m68k.d[0] & WORD_SIGN);
    gen_native_charge(4u);
    find_step(is_right);
    set_mine(STATUS, 1, (mine(STATUS, 1) & ~FACES_LEFT) | is_right);
    branches(12u, !is_right, 8u);
    passes = !branches(is_right ? 24u : 28u, (m68k.d[2] & 0xFFFFu) < (m68k.d[0] & 0xFFFFu), 8u);
    if (passes) {
        if (is_right) set_word(m68k.d[2], m68k.d[0]);
        else set_byte(m68k.d[2], m68k.d[0]);
        m68k.d[0] = 0u;
        gen_native_charge(8u);
    }
    if (is_right) {
        set_word(m68k.d[2], 0u - m68k.d[2]);
        gen_native_charge(14u);
    }
    set_mine(X_POSITION, 2, mine(X_POSITION, 2) + m68k.d[2]);
    gen_native_charge(16u);
}

static void approach_y(void)
{
    u32 all;
    m68k.d[2] = 1u;
    set_word(m68k.d[1], mine(Y_POSITION, 2) - gen_load(TARGET_Y, 2));
    carry(mine(Y_POSITION, 2) < gen_load(TARGET_Y, 2));
    if (branches(28u, !(m68k.d[1] & 0xFFFFu), 8u)) return;
    if (!branches(0u, m68k.d[1] & WORD_SIGN, 8u)) {
        set_word(m68k.d[2], 0xFFFFu);
        gen_native_charge(4u);
    }
    set_word(m68k.d[2], share_word(m68k.d[2]));
    all = mine(Y_POSITION, 2) + (m68k.d[2] & 0xFFFFu);
    set_mine(Y_POSITION, 2, all);
    carry(all >> 16);
    gen_native_charge(16u);
}

static void land(void)
{
    gen_store(CPU_STATE, 2, FOLLOWS);
    set_mine(CONTROL, 1, 0u);
    stop();
    set_mine(STATUS, 1, (mine(STATUS, 1) & IS_UNDER_WATER) | IN_AIR);
    set_mine(MOVE_LOCK, 2, 0u);
    set_mine(ART, 2, mine(ART, 2) & ~HIGH_ART);
    if (!branches(120u, !(gen_load(m68k.a[1] + ART, 1) & BYTE_SIGN), 8u)) {
        set_mine(ART, 2, mine(ART, 2) | HIGH_ART);
        gen_native_charge(20u);
    }
    set_mine(TOP_SOLID, 1, gen_load(m68k.a[1] + TOP_SOLID, 1));
    set_mine(LEFT_SOLID, 1, test(1, gen_load(m68k.a[1] + LEFT_SOLID, 1)));
    gen_native_charge(40u);
}

static void fly_in(void)
{
    u32 place, index = gen_load(TRAIL_INDEX, 2);
    if (is_lost()) return;
    set_word(m68k.d[2], TRAIL_STEP);
    set_word(m68k.d[3], index);
    set_byte(m68k.d[3], difference(1, index, TRAIL_STEP));
    place = (u32)(s32)(s16)m68k.d[3];
    gen_store(TARGET_X, 2, gen_load(POSITION_TRAIL + place, 2));
    gen_store(TARGET_Y, 2, test(2, gen_load(POSITION_TRAIL + 2u + place, 2)));
    m68k.a[2] = POSITION_TRAIL;
    gen_native_charge(90u);
    call(0x14918u, ANIMATE_FLIGHT);
    place = (u32)(s32)(s16)m68k.d[3];
    approach_x();
    approach_y();
    m68k.a[2] = STATUS_TRAIL;
    set_byte(m68k.d[2], test(1, gen_load(STATUS_TRAIL + 2u + place, 1) & NO_FLYING_IN));
    if (branches(30u, m68k.d[2] & 0xFFu, 8u)) return;
    set_word(m68k.d[1], test(2, (m68k.d[1] | m68k.d[0]) & 0xFFFFu));
    if (branches(4u, m68k.d[1] & 0xFFFFu, 8u)) return;
    land();
}

void Tails_FollowSonic(void);
void Tails_CheckDistance(void);
void Tails_StandBy(void);
void Tails_CarryControl(void);
void Tails_HoldSonic(void);

/* The routine's other entries */
static u32 is_elsewhere(void)
{
    switch (m68k.pc) {
    case ENTRY: return 0u;
    case FOLLOW: case PANIC: Tails_FollowSonic(); return 1u;
    case RESET: case CHECK_DISTANCE: Tails_CheckDistance(); return 1u;
    case STAND_BY: Tails_StandBy(); return 1u;
    case HOLD_SONIC: case GRAB_SONIC: Tails_HoldSonic(); return 1u;
    default: Tails_CarryControl(); return 1u;
    }
}

void Tails_CPU_Control(void)
{
    u32 state;
    if (is_elsewhere()) return;
    set_byte(m68k.d[0], gen_load(PARTNER_PAD, 1) & ANY_BUTTON);
    if (!branches(20u, !(m68k.d[0] & 0xFFu), 8u)) {
        gen_store(HUMAN_FRAMES, 2, HUMAN_TIME);
        gen_native_charge(16u);
    }
    m68k.a[1] = SONIC;
    set_word(m68k.d[0], test(2, gen_load(STATES + gen_load(CPU_STATE, 2), 2)));
    state = STATES + (m68k.d[0] & 0xFFFFu);
    gen_native_charge(48u);
    if (state == START) start_level();
    else if (state == WAIT) wait_to_fly_in();
    else if (state == FLY_IN) fly_in();
    else {
        m68k.pc = state;
        return;
    }
    gen_native_charge(16u);
}
