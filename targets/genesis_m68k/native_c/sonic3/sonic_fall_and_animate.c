/* A dead Sonic falls out of the picture and loses a life or races on; and which animation code is due */
#include "s3_player.h"

#define SONIC 0xFFFFB000u
#define GAME_CARD 0xFFFFB094u
#define OVER_CARD 0xFFFFB0DEu
#define CARD_CODE 0x0002C9ACu
#define RESTARTED 0xFFFFF74Au
#define CAMERA_LOCKS 0xFFFFEE0Au
#define CAMERA_Y 0xFFFFEE7Cu
#define LIVES 0xFFFFFE12u
#define TIME_IS_OVER 0xFFFFFE1Au
#define UPDATES_LIVES 0xFFFFFE1Cu
#define CLOCK_RUNS 0xFFFFFE1Eu
#define RINGS 0xFFFFFE20u
#define SAVED_POSITION 0xFFFFFE2Eu
#define SAVED_ART 0xFFFFFE38u
#define EXTRA_LIFE_FLAGS 0xFFFFFE1Bu
#define OTHER_SAVED_POSITION 0xFFFFFE4Cu
#define OTHER_SAVED_ART 0xFFFFFE56u
#define OTHER_CLOCK_RUNS 0xFFFFFEC7u
#define OTHER_RINGS 0xFFFFFED0u
#define PLAYER_MODE 0xFFFFFF08u
#define RESPAWN_TABLE_KEPT 0xFFFFFF97u
#define TWO_PLAYERS 0xFFFFFFD8u

enum { PLAY_MUSIC = 0x0015E2, LOAD_PATTERNS = 0x0019D0 };
enum { ANIMATE = 0x01344C, LOAD_ART = 0x013A22, ANIMATE_SMALL = 0x013A8C, LOAD_SMALL_ART = 0x013DF0 };
enum { FLY_AGAIN = 0x014B58, ENTRY_CHECK_FALL = 0x013230 };
enum { ROUTINE = 5, ART = 0xA, X_POSITION = 0x10, Y_POSITION = 0x14, X_SPEED = 0x18, GROUND_SPEED = 0x1C };
enum { ANIMATION = 0x20, FRAME = 0x22, STATUS = 0x2A, CONTROL = 0x2E, MOVE_LOCK = 0x32 };
enum { HAS_SHOES = 0x36, CHARACTER = 0x38, SPIN_DASH = 0x3D };
enum { RESTART_DELAY = 0x3E, SOLID_BITS = 0x46, IN_AIR = 2, WAITS = 5 };
enum { RUNS = 2, RESTARTS = 8, SCREEN_HEIGHT = 0x100, HIDDEN_LINES = 0x70, GAME_OVER_MUSIC = 0x27 };

static u32 leave_to(u32 target)
{
    m68k.pc = target;
    return 0u;
}

static u32 end_game(u32 first_frame)
{
    set_mine(RESTART_DELAY, 2, 0u);
    gen_store(GAME_CARD, 4, CARD_CODE);
    gen_store(OVER_CARD, 4, CARD_CODE);
    gen_store(GAME_CARD + FRAME, 1, first_frame);
    gen_store(OVER_CARD + FRAME, 1, first_frame + 1u);
    gen_store(GAME_CARD + RESTART_DELAY, 2, m68k.a[0]);
    gen_store(CLOCK_RUNS, 1, 0u);
    gen_store(OTHER_CLOCK_RUNS, 1, 0u);
    set_mine(ROUTINE, 1, RESTARTS);
    set_word(m68k.d[0], test(2, GAME_OVER_MUSIC));
    gen_native_charge(164u);
    call(0x132E2u, PLAY_MUSIC);
    m68k.d[0] = test(4, 3u);
    gen_native_charge(16u);
    return leave_to(LOAD_PATTERNS);
}

static u32 lose_life(void)
{
    set_mine(ROUTINE, 1, RESTARTS);
    set_mine(RESTART_DELAY, 2, 60u);
    gen_store(RESPAWN_TABLE_KEPT, 1, 0u);
    gen_store(UPDATES_LIVES, 1, gen_load(UPDATES_LIVES, 1) + 1u);
    gen_store(LIVES, 1, difference(1, gen_load(LIVES, 1), 1u));
    if (!branches(80u, gen_load(LIVES, 1), 8u)) {
        gen_store(TIME_IS_OVER, 1, 0u);
        gen_native_charge(16u);
        return end_game(0u);
    }
    if (branches(12u, !test(1, gen_load(TIME_IS_OVER, 1)), 8u)) return 1u;
    gen_native_charge(10u);
    return end_game(2u);
}

static u32 race_again(void)
{
    u32 is_other = m68k.a[0] != SONIC;
    u32 position = is_other ? OTHER_SAVED_POSITION : SAVED_POSITION;
    u32 art = is_other ? OTHER_SAVED_ART : SAVED_ART;
    set_mine(ROUTINE, 1, RUNS);
    gen_store(CAMERA_LOCKS + is_other, 1, 0u);
    set_mine(X_POSITION, 2, gen_load(position, 2));
    set_mine(Y_POSITION, 2, gen_load(position + 2u, 2));
    set_mine(ART, 2, gen_load(art, 2));
    set_mine(SOLID_BITS, 2, gen_load(art + 2u, 2));
    gen_store(is_other ? OTHER_RINGS : RINGS, 2, 0u);
    if (!is_other) gen_store(EXTRA_LIFE_FLAGS, 1, 0u);
    gen_store(RESTARTED + is_other, 1, 1u);
    set_mine(CONTROL, 1, 0u);
    set_mine(ANIMATION, 1, WAITS);
    set_mine(X_SPEED, 4, 0u);
    set_mine(GROUND_SPEED, 2, 0u);
    set_mine(STATUS, 1, IN_AIR);
    set_mine(MOVE_LOCK, 2, 0u);
    set_mine(RESTART_DELAY, 2, 0u);
    set_mine(HAS_SHOES, 1, 0u);
    gen_native_charge(is_other ? 308u : 332u);
    set_speeds_of_character();
    return 1u;
}

static u32 check_fall(void)
{
    u32 is_other = m68k.a[0] != SONIC, races = gen_load(TWO_PLAYERS, 2);
    gen_store(CAMERA_LOCKS + is_other, 1, 1u);
    set_mine(SPIN_DASH, 1, 0u);
    set_word(m68k.d[0], gen_load(CAMERA_Y, 2) + SCREEN_HEIGHT);
    m68k.sr = (u16)((m68k.sr & ~X) | (gen_load(CAMERA_Y, 2) >= 0xFF00u) * X);
    if (!branches(is_other ? 84u : 92u, !races, 8u)) {
        set_word(m68k.d[0], difference(2, m68k.d[0], HIDDEN_LINES));
        gen_native_charge(8u);
    }
    compare(2, m68k.d[0], mine(Y_POSITION, 2));
    if (branches(12u, (s16)m68k.d[0] >= (s16)mine(Y_POSITION, 2), 12u)) return 1u;
    if (branches(12u, races, 12u)) return race_again();
    if (!branches(16u, mine(CHARACTER, 1) != 1u, 8u) && !branches(16u, gen_load(PLAYER_MODE, 2) == 2u, 8u)) {
        set_mine(ROUTINE, 1, test(1, RUNS));
        gen_native_charge(26u);
        return leave_to(FLY_AGAIN);
    }
    return lose_life();
}

static void animate_and_load(void)
{
    u32 races = branches(12u, test(2, gen_load(TWO_PLAYERS, 2)), 8u);
    if (races) call(0x13444u, ANIMATE_SMALL);
    else call(0x1343Eu, ANIMATE);
    gen_native_charge(10u);
    leave_to(races ? LOAD_SMALL_ART : LOAD_ART);
}

void Sonic_FallAndAnimate(void)
{
    u32 returns = 0u;
    if (m68k.pc == ENTRY_CHECK_FALL) returns = check_fall();
    else animate_and_load();
    if (returns) gen_native_charge(16u);
}
