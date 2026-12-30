/* Sonic hurt, dead, drowned or waiting to start again, and the cursor of the object-placing cheat */
#include "s3_player.h"

#define NEW_PAD 0xFFFFF605u
#define IGNORES_BOTTOM 0xFFFFF665u
#define SCROLL_X_PACE 0xFFFFEE00u
#define SCROLL_Y_PACE 0xFFFFEE02u
#define CAMERA_BOTTOM 0xFFFFEE1Au
#define RESTARTS_LEVEL 0xFFFFFE02u
#define DEBUG_PLACEMENT 0xFFFFFE08u

enum { KILL = 0x011562, RECORD = 0x011E70, LEVEL_BOUNDS = 0x01274E, LEVEL_COLLISION = 0x012E12, CHECK_FALL = 0x013230 };
enum { ANIMATE_AND_LOAD = 0x013438, MOVE_AND_FALL = 0x0191F6, MOVE = 0x019216, DRAW = 0x019240 };
enum { PLACE_OBJECTS = 0x05B520, LOAD_ART = 0x013A22, ENTRY_PLACE_OBJECTS = 0x011BCA, FRAME = 0x22, FRAMES = 0xD9 };
enum { ENTRY_HURT = 0x013142, ENTRY_DEATH = 0x0131FE, ENTRY_RESTART = 0x0133D4, ENTRY_CAMERA_WAIT = 0x0133E8 };
enum { AFTER_LANDING = 0x01318A };
enum { ROUTINE = 5, PRIORITY = 8, Y_POSITION = 0x14, X_SPEED = 0x18, Y_SPEED = 0x1A, GROUND_SPEED = 0x1C };
enum { ANIMATION = 0x20, STATUS = 0x2A, CONTROL = 0x2E, INVULNERABLE = 0x34, SPIN_DASH = 0x3D, RESTART_DELAY = 0x3E };
enum { IN_AIR = 2, IS_UNDER_WATER = 0x40, HOLDS_B = 0x10, RUNS = 2 };

static void leave_to(u32 target)
{
    m68k.pc = target;
    gen_native_charge(12u);
}

/* Every way ends so. */
static void show(u32 site)
{
    call(site, ANIMATE_AND_LOAD);
    leave_to(DRAW);
}

static void place_objects(void)
{
    u32 frame = (mine(FRAME, 1) + (is_tick() ? 1u : 0u)) & 0xFFu;
    if (branches(16u, gen_load(DEBUG_PLACEMENT + 1u, 1) == 1u, 8u)) {
        test(1, 0u);
        leave_to(is_tick() ? PLACE_OBJECTS : DRAW);
        return;
    }
    if (!branches(16u, !(gen_load(NEW_PAD, 1) & HOLDS_B), 8u)) {
        gen_store(DEBUG_PLACEMENT, 2, 0u);
        gen_native_charge(16u);
    }
    m68k.sr = (u16)((m68k.sr & ~X) | (frame == 0u) * X);
    set_mine(FRAME, 1, frame);
    compare(1, frame, FRAMES);
    if (!branches(32u, frame < FRAMES, 8u)) {
        set_mine(FRAME, 1, test(1, 0u));
        gen_native_charge(16u);
    }
    call(0x11BF2u, LOAD_ART);
    leave_to(DRAW);
}

static u32 lands(void)
{
    enter(AFTER_LANDING);
    if (!branches(30u, test(1, gen_load(IGNORES_BOTTOM, 1)), 8u)) {
        set_word(m68k.d[0], sum(2, gen_load(CAMERA_BOTTOM, 2), 0xE0u));
        compare(2, m68k.d[0], mine(Y_POSITION, 2));
        if (branches(32u, (s16)m68k.d[0] < (s16)mine(Y_POSITION, 2), 12u)) {
            leave_to(KILL);
            return 0u;
        }
    }
    call_as_object(0x131B6u, LEVEL_COLLISION);
    if (branches(16u, mine(STATUS, 1) & IN_AIR, 8u)) {
        set_codes(Z, IN_AIR, 0u);
    } else {
        m68k.d[0] = 0u;
        set_mine(X_SPEED, 4, 0u);
        set_mine(GROUND_SPEED, 2, 0u);
        set_mine(CONTROL, 1, 0u);
        set_mine(ANIMATION, 1, 0u);
        set_mine(PRIORITY, 2, 0x100u);
        set_mine(ROUTINE, 1, RUNS);
        set_mine(INVULNERABLE, 1, 0x78u);
        set_mine(SPIN_DASH, 1, test(1, 0u));
        gen_native_charge(132u);
    }
    leave();
    gen_native_charge(16u);
    return 1u;
}

static void be_hurt(void)
{
    u32 is_wet = mine(STATUS, 1) & IS_UNDER_WATER;
    if (starts_debug()) return;
    call(0x1315Cu, MOVE);
    stay_with_fall(is_wet ? 0x10 : 0x30);
    set_mine(Y_SPEED, 2, sum(2, mine(Y_SPEED, 2), share_word(0x30u)));
    gen_native_charge(20u);
    if (!branches(16u, !is_wet, 8u)) {
        set_mine(Y_SPEED, 2, difference(2, mine(Y_SPEED, 2), share_word(0x20u)));
        gen_native_charge(20u);
    }
    wrap_position();
    if (!lands()) return;
    call(0x1318Au, LEVEL_BOUNDS);
    call(0x1318Eu, RECORD);
    show(0x13192u);
}

static void die(void)
{
    if (starts_debug()) return;
    call(0x13218u, CHECK_FALL);
    call(0x1321Cu, MOVE_AND_FALL);
    call(0x13222u, RECORD);
    show(0x13226u);
}

static void wait_to_restart(void)
{
    gen_native_charge(16u);
    if (branches(12u, !test(2, mine(RESTART_DELAY, 2)), 8u) || !is_tick()) return;
    set_mine(RESTART_DELAY, 2, difference(2, mine(RESTART_DELAY, 2), 1u));
    if (branches(16u, mine(RESTART_DELAY, 2), 8u)) return;
    gen_store(RESTARTS_LEVEL, 2, test(2, 1u));
    gen_native_charge(16u);
}

static void wait_for_camera(void)
{
    if (!branches(12u, test(2, gen_load(SCROLL_X_PACE, 2)), 8u)
        && !branches(12u, test(2, gen_load(SCROLL_Y_PACE, 2)), 8u)) {
        set_mine(ROUTINE, 1, test(1, RUNS));
        gen_native_charge(16u);
    }
    show(0x133FAu);
}

static void drown(void)
{
    if (starts_debug()) return;
    call(0x1341Eu, MOVE);
    stay_with_fall(0x10);
    set_mine(Y_SPEED, 2, sum(2, mine(Y_SPEED, 2), share_word(0x10u)));
    gen_native_charge(20u);
    call(0x1342Au, RECORD);
    show(0x1342Eu);
}

void Sonic_HurtAndDeath(void)
{
    if (m68k.pc == ENTRY_PLACE_OBJECTS) place_objects();
    else if (m68k.pc == ENTRY_HURT) be_hurt();
    else if (m68k.pc == ENTRY_DEATH) die();
    else if (m68k.pc == ENTRY_RESTART) wait_to_restart();
    else if (m68k.pc == ENTRY_CAMERA_WAIT) wait_for_camera();
    else drown();
}
