/* Tails flies and swims: his strength, how he rises and sinks, the top of the screen, and the picture and sound of it */
#include "s3_player.h"

#define NEW_BUTTONS 0xFFFFF66Bu
#define CARRIES_SONIC 0xFFFFF73Eu
#define CAMERA_TOP 0xFFFFEE18u
#define FRAME_COUNT 0xFFFFFE05u
#define IS_COMPETITION 0xFFFFFFD8u
#define FLIGHT_SOUND 0xFFFFFFBAu
#define TIRED_SOUND 0xFFFFFFBBu

enum { ENTRY_ANIMATE = 0x0154C4, PLAY_SOUND = 0x00160A };
enum { RENDER_FLAGS = 4, Y_POSITION = 0x14, Y_SPEED = 0x1A, ANIMATION = 0x20, FLIGHT_TIME = 0x25, STATUS = 0x2A, FLIGHT = 0x2F };
enum { IS_ON_SCREEN = 0x80, IS_UNDER_WATER = 0x40, JUMP_BUTTONS = 0x70 };
enum { FALLS_SLOWLY = 1, STARTS_TO_RISE = 2, LAST_RISE = 0x20, FASTEST_RISE = -0x100, LIFT = 0x20, GRAVITY = 8 };
enum { FLIES = 0x20, FLIES_UP = 0x21, CARRIES = 2, IS_TIRED = 0x24, SWIMS = 0x25, SWIMS_UP = 0x26, SWIMS_WITH_SONIC = 0x27 };
enum { IS_TIRED_OF_SWIMMING = 0x28, FRAMES_PER_SOUND = 0x10, EDGE_OF_SCREEN = 0x10 };

static void use_time(void)
{
    if (!is_tick()) return;
    if (branches(20u, !(gen_load(FRAME_COUNT, 1) & 1u), 8u)) return;
    if (branches(12u, !mine(FLIGHT_TIME, 1), 8u)) return;
    set_mine(FLIGHT_TIME, 1, mine(FLIGHT_TIME, 1) - 1u);
    gen_native_charge(16u);
}

static void rise(void)
{
    if (!branches(16u, (s16)mine(Y_SPEED, 2) < FASTEST_RISE, 8u)) {
        set_mine(Y_SPEED, 2, mine(Y_SPEED, 2) - share_word(LIFT));
        stay_with_fall(LIFT); /* the move comes next: it is ahead by as much */
        set_mine(FLIGHT, 1, mine(FLIGHT, 1) + (is_tick() ? 1u : 0u));
        gen_native_charge(10u);
        if (branches(52u, mine(FLIGHT, 1) != LAST_RISE, 8u)) return;
        gen_native_charge(16u);
    } else gen_native_charge(26u);
    set_mine(FLIGHT, 1, FALLS_SLOWLY);
}

static u32 can_rise(void)
{
    if (branches(20u, !(gen_load(NEW_BUTTONS, 1) & JUMP_BUTTONS), 8u)) return 0u;
    if (branches(16u, (s16)mine(Y_SPEED, 2) < FASTEST_RISE, 8u)) return 0u;
    if (branches(12u, !mine(FLIGHT_TIME, 1), 8u)) return 0u;
    if (branches(16u, !(mine(STATUS, 1) & IS_UNDER_WATER), 8u)) return 1u;
    return !branches(12u, gen_load(CARRIES_SONIC, 1), 8u);
}

static void sink(void)
{
    if (can_rise()) {
        set_mine(FLIGHT, 1, STARTS_TO_RISE);
        gen_native_charge(16u);
    }
    set_mine(Y_SPEED, 2, mine(Y_SPEED, 2) + share_word(GRAVITY));
    stay_with_fall(-GRAVITY);
    gen_native_charge(20u);
}

static void stay_on_screen(void)
{
    u32 top = gen_load(CAMERA_TOP, 2) + EDGE_OF_SCREEN;
    set_word(m68k.d[0], top);
    carry(top >> 16);
    if (branches(32u, (s16)top < (s16)mine(Y_POSITION, 2), 8u)) return;
    if (branches(12u, !(mine(Y_SPEED, 2) & WORD_SIGN), 8u)) return;
    set_mine(Y_SPEED, 2, 0u);
    gen_native_charge(16u);
}

static void choose(u32 animation)
{
    m68k.d[0] = animation;
    gen_native_charge(4u);
}

static void show(u32 sound)
{
    u32 frames = gen_load(FRAME_COUNT, 1) + 8u;
    set_mine(ANIMATION, 1, m68k.d[0]);
    set_codes(CODES_BUT_X, mine(RENDER_FLAGS, 1) << 24, 0u);
    if (branches(24u, !(mine(RENDER_FLAGS, 1) & IS_ON_SCREEN), 8u)) return;
    set_byte(m68k.d[0], frames % FRAMES_PER_SOUND);
    set_codes(CODES, frames % FRAMES_PER_SOUND, (frames >> 8) * X);
    if (branches(24u, frames % FRAMES_PER_SOUND, 8u)) return;
    m68k.d[0] = sound;
    set_codes(CODES_BUT_X, sound, 0u);
    gen_native_charge(4u);
    if (is_tick()) call(sound == TIRED_SOUND ? 0x15504u : 0x15524u, PLAY_SOUND);
}

static void animate_in_air(void)
{
    choose(FLIES);
    if (!branches(12u, gen_load(IS_COMPETITION, 2), 8u)) {
        if (!branches(12u, !(mine(Y_SPEED, 2) & WORD_SIGN), 8u)) choose(FLIES_UP);
        if (!branches(12u, !gen_load(CARRIES_SONIC, 1), 8u)) {
            choose(m68k.d[0] + CARRIES);
            carry(0u);
        }
        if (!branches(12u, mine(FLIGHT_TIME, 1), 8u)) {
            choose(IS_TIRED);
            show(TIRED_SOUND);
            return;
        }
    }
    show(FLIGHT_SOUND);
}

static void animate_in_water(void)
{
    choose(SWIMS);
    if (!branches(12u, !(mine(Y_SPEED, 2) & WORD_SIGN), 8u)) choose(SWIMS_UP);
    if (!branches(12u, !gen_load(CARRIES_SONIC, 1), 8u)) choose(SWIMS_WITH_SONIC);
    if (!branches(12u, mine(FLIGHT_TIME, 1), 8u)) choose(IS_TIRED_OF_SWIMMING);
    set_mine(ANIMATION, 1, m68k.d[0]);
    set_codes(CODES_BUT_X, m68k.d[0], 0u);
    gen_native_charge(12u);
}

void Tails_Flight(void)
{
    if (m68k.pc != ENTRY_ANIMATE) {
        use_time();
        if (branches(16u, mine(FLIGHT, 1) == FALLS_SLOWLY, 8u)) sink();
        else rise();
        stay_on_screen();
    }
    if (branches(16u, mine(STATUS, 1) & IS_UNDER_WATER, 8u)) animate_in_water();
    else animate_in_air();
    gen_native_charge(16u);
}
