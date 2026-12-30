/* Obj_Tails: the second player's object, from its set-up to its picture, and the powers that run out */
#include "s3_player.h"

#define SPEEDS 0xFFFFFEC0u
#define CAMERA_SHIFT 0xFFFFEE2Eu
#define DUST 0xFFFFCC9Eu
#define ROUTINES 0x00014412u
#define MODES 0x0001461Eu
#define SPRITES_OF_TAILS 0x00143488u
#define SONIC 0xFFFFB000u
#define SONIC_BUTTONS 0xFFFFF602u
#define BUTTONS 0xFFFFF66Au
#define PARTNER_PAD 0xFFFFF606u
#define HUMAN_FRAMES 0xFFFFF702u
#define FRAMES_AWAY 0xFFFFF704u
#define CPU_STATE 0xFFFFF708u
#define CARRIES_SONIC 0xFFFFF73Eu
#define SKIPS_INTRO 0xFFFFF746u
#define TAILS_OBJECT 0xFFFFCC0Au
#define TAILS_CODE 0x00016B82u
#define LOCKS_PARTNER 0xFFFFF7CBu
#define PLAYER_MODE 0xFFFFFF08u
#define PAD 0xFFFFF604u
#define TILTS 0xFFFFF768u
#define REVERTS_ANIMATION 0xFFFFF7C9u
#define LOCKS_CONTROLS 0xFFFFF7CAu
#define DEBUG_PLACEMENT 0xFFFFFE08u
#define LAST_STAR_POST 0xFFFFFE2Au
#define SAVED_POSITION 0xFFFFFE2Eu
#define SAVED_ART 0xFFFFFE38u
#define BONUS_ENTRY 0xFFFFFE48u
#define SOUND_IS_KEPT 0xFFFFF7AAu
#define FRAME_COUNT 0xFFFFFE05u
#define LEVEL_MUSIC 0xFFFFFF90u
#define TWO_PLAYERS 0xFFFFFFD8u

enum { CONTROL_BY_CPU = 0x0146DE, TOUCH_OBJECTS = 0x011168, CHECK_WATER = 0x015284, RECORD = 0x011E70 };
enum { PLAY_MUSIC = 0x0015E2, CHANGE_TEMPO = 0x00164C, ANIMATE = 0x01636A, LOAD_ART = 0x016756, DRAW = 0x019240 };
enum { PLACE_WITH_DEBUG = 0x0143CC, ENTRY_DISPLAY = 0x014626, AFTER_DISPLAY = 0x0145D6 };
enum { HURT = 0x01620A, DEATH = 0x0162C4, RESTART = 0x0162F4, CAMERA_WAIT = 0x016308, DROWNING = 0x016324 };
enum { ANIMATE_AND_LOAD = 0x016356, FLIES_IN = 4 };
enum { RENDER_FLAGS = 4, ROUTINE = 5, HEIGHT = 6, PRIORITY = 8, ART = 0xA, SPRITES = 0xC, X_POSITION = 0x10 };
enum { Y_POSITION = 0x14, Y_RADIUS = 0x1E, ANIMATION = 0x20, LAST_ANIMATION = 0x21, STATUS = 0x2A, POWERS = 0x2B };
enum { AIR_LEFT = 0x2C, CONTROL = 0x2E, FLIGHT = 0x2F, FLIPS_LEFT = 0x30, INVULNERABLE = 0x34 };
enum { INVINCIBLE = 0x35, HAS_SHOES = 0x36, CHARACTER = 0x38, TILT = 0x3A, NORMAL_Y_RADIUS = 0x44, SOLID_BITS = 0x46 };
enum { MODE_BITS = 6, HOLDS_C = 0x20, RUNS = 2, IS_INVINCIBLE = 2, IS_FAST = 4, LEAST_AIR = 12 };
enum { IN_AIR = 2, HIGH_ART = 0x8000, TAILS_ALONE = 2, FIRST_LATE_STATE = 0x1A, PARENT = 0x30 };
enum { STANDS_BY_ALONE = 0x12, FLIES_RIGHT = 0x20 };

static u32 leave_to(u32 target)
{
    m68k.pc = target;
    return 0u;
}

static void blink(void)
{
    u32 frames = mine(INVULNERABLE, 1);
    set_byte(m68k.d[0], test(1, frames));
    if (!branches(12u, frames == 0u, 8u)) {
        set_mine(INVULNERABLE, 1, frames - (is_tick() ? 1u : 0u));
        set_byte(m68k.d[0], frames >> 3);
        set_codes(CODES, frames >> 3, (frames >> 2 & 1u) * (X | C));
        if (branches(28u, !(frames & 4u), 8u)) return;
    }
    call(0x14634u, DRAW);
}

static u32 has_run_out(u32 power, u32 timer)
{
    if (!is_tick()) return 0u;
    set_codes(Z, mine(POWERS, 1) & power, 0u);
    if (branches(16u, !(mine(POWERS, 1) & power), 8u)) return 0u;
    if (branches(12u, !test(1, mine(timer, 1)), 8u)) return 0u;
    set_byte(m68k.d[0], test(1, gen_load(FRAME_COUNT, 1) & 7u));
    if (branches(20u, m68k.d[0] & 7u, 8u)) return 0u;
    set_mine(timer, 1, difference(1, mine(timer, 1), 1u));
    return !branches(16u, mine(timer, 1), 8u);
}

static void lose_power(u32 power)
{
    set_mine(POWERS, 1, mine(POWERS, 1) & ~power);
    gen_native_charge(20u);
}

static void end_invincibility(void)
{
    if (!branches(12u, test(1, gen_load(SOUND_IS_KEPT, 1)), 8u)) {
        compare(1, mine(AIR_LEFT, 1), LEAST_AIR);
        if (!branches(16u, mine(AIR_LEFT, 1) < LEAST_AIR, 8u)) {
            set_word(m68k.d[0], test(2, gen_load(LEVEL_MUSIC, 2)));
            gen_native_charge(12u);
            call(0x1466Au, PLAY_MUSIC);
        }
    }
    lose_power(IS_INVINCIBLE);
}

static u32 slow_down(void)
{
    if (branches(12u, gen_load(TWO_PLAYERS, 2), 8u)) {
        set_speeds_of_character();
        set_codes(Z, mine(POWERS, 1) & IS_FAST, 0u);
        lose_power(IS_FAST);
        return 1u;
    }
    set_speeds(0x600u, 0xCu, 0x80u);
    lose_power(IS_FAST);
    m68k.d[0] = test(4, 0u);
    gen_native_charge(16u);
    return leave_to(CHANGE_TEMPO);
}

static u32 display(void)
{
    blink();
    if (has_run_out(IS_INVINCIBLE, INVINCIBLE)) end_invincibility();
    return has_run_out(IS_FAST, HAS_SHOES) ? slow_down() : 1u;
}

static void choose_art_alone(void)
{
    if (branches(12u, gen_load(LAST_STAR_POST, 1), 8u)) return;
    set_mine(ART, 2, 0x6A0u);
    set_mine(SOLID_BITS, 2, 0xC0Du);
    if (branches(64u, gen_load(BONUS_ENTRY, 1) == 2u, 8u)) return;
    gen_store(SAVED_POSITION, 2, mine(X_POSITION, 2));
    gen_store(SAVED_POSITION + 2u, 2, mine(Y_POSITION, 2));
    gen_store(SAVED_ART, 4, mine(ART, 2) << 16 | mine(SOLID_BITS, 2));
    gen_native_charge(90u);
}

static void choose_art_of_sonic(void)
{
    set_mine(ART, 2, 0x6A0u);
    set_mine(SOLID_BITS, 2, gen_load(SONIC + SOLID_BITS, 2));
    if (branches(48u, !(gen_load(SONIC + ART, 2) & HIGH_ART), 8u)) return;
    set_mine(ART, 2, 0x6A0u | HIGH_ART);
    gen_native_charge(20u);
}

static void begin(void)
{
    u32 state = gen_load(CPU_STATE, 2);
    set_mine(ROUTINE, 1, RUNS);
    set_mine(Y_RADIUS, 2, 0xF09u);
    set_mine(NORMAL_Y_RADIUS, 2, 0xF09u);
    set_mine(SPRITES, 4, SPRITES_OF_TAILS);
    set_mine(PRIORITY, 2, 0x100u);
    set_mine(HEIGHT, 2, 0x1818u);
    set_mine(RENDER_FLAGS, 1, 0x84u);
    set_mine(CHARACTER, 1, 1u);
    set_speeds(0x600u, 0xCu, 0x80u);
    if (branches(200u, gen_load(PLAYER_MODE, 2) != TAILS_ALONE, 8u)) choose_art_of_sonic();
    else choose_art_alone();
    set_mine(FLIPS_LEFT, 2, 4u);
    set_mine(AIR_LEFT, 1, 30u);
    if (!branches(64u, state == FLIES_RIGHT, 8u) && !branches(16u, state == STANDS_BY_ALONE, 8u)) {
        gen_store(CPU_STATE, 2, 0u);
        gen_native_charge(16u);
    }
    gen_store(HUMAN_FRAMES, 2, 0u);
    gen_store(FRAMES_AWAY, 2, 0u);
    gen_store(TAILS_OBJECT, 4, TAILS_CODE);
    gen_store(TAILS_OBJECT + PARENT, 2, m68k.a[0]);
    gen_store(SKIPS_INTRO, 1, test(1, gen_load(LAST_STAR_POST, 1)));
    m68k.sr &= (u16)~X;
    gen_native_charge(104u);
}

static void move_by_mode(void)
{
    m68k.d[0] = mine(STATUS, 1) & MODE_BITS;
    set_word(m68k.d[1], test(2, gen_load(MODES + m68k.d[0], 2)));
    gen_native_charge(38u);
    call_as_object(0x145BCu, MODES + (u32)(s32)(s16)m68k.d[1]);
}

static void show(void)
{
    set_mine(TILT, 2, gen_load(TILTS, 1) << 8 | gen_load(TILTS + 2u, 1));
    if (!branches(52u, !test(1, gen_load(REVERTS_ANIMATION, 1)), 8u) && !branches(12u, test(1, mine(ANIMATION, 1)), 8u)) {
        set_mine(ANIMATION, 1, test(1, mine(LAST_ANIMATION, 1)));
        gen_native_charge(20u);
    }
    set_codes(Z, mine(CONTROL, 1) & 2u, 0u);
    if (!branches(16u, mine(CONTROL, 1) & 2u, 8u)) {
        call(0x14604u, ANIMATE);
        call(0x14608u, LOAD_ART);
    }
    set_byte(m68k.d[0], test(1, mine(CONTROL, 1) & 0xA0u));
    if (!branches(20u, m68k.d[0] & 0xFFu, 8u) && is_tick()) call(0x14616u, TOUCH_OBJECTS);
    gen_native_charge(16u);
}

/* The computer plays Tails once in a frame of the console. Until then he holds the same buttons. Only its flight back to
 * Sonic is a movement of its own: that goes on in every pass. */
static u32 waits_for_tick(void)
{
    u32 state = gen_load(CPU_STATE, 2);
    if (is_tick() || state == FLIES_IN) return 0u;
    if (m68k.a[0] == SONIC) return state >= FIRST_LATE_STATE && !gen_load(LOCKS_CONTROLS, 1);
    return !gen_load(LOCKS_PARTNER, 1) && !gen_load(HUMAN_FRAMES, 2);
}

static u32 needs_cpu(void)
{
    if (waits_for_tick()) return 0u;
    if (branches(10u, m68k.a[0] != SONIC, 8u)) {
        if (branches(12u, gen_load(LOCKS_PARTNER, 1), 8u)) return 0u;
        gen_store(BUTTONS, 2, gen_load(PARTNER_PAD, 2));
        gen_native_charge(20u);
        return 1u;
    }
    gen_store(BUTTONS, 2, gen_load(SONIC_BUTTONS, 2));
    if (branches(32u, gen_load(LOCKS_CONTROLS, 1), 8u)) return 0u;
    gen_store(BUTTONS, 2, gen_load(PAD, 2));
    gen_store(SONIC_BUTTONS, 2, gen_load(PAD, 2));
    if (branches(56u, gen_load(CPU_STATE, 2) >= FIRST_LATE_STATE, 8u)) return 1u;
    gen_native_charge(10u);
    return 0u;
}

static void be_held(void)
{
    set_mine(FLIGHT, 1, 0u);
    if (branches(28u, !gen_load(CARRIES_SONIC, 1), 8u)) return;
    m68k.a[1] = SONIC;
    gen_store(SONIC + CONTROL, 1, 0u);
    gen_store(SONIC + STATUS, 1, gen_load(SONIC + STATUS, 1) | IN_AIR);
    gen_store(CARRIES_SONIC, 2, 0u);
    gen_native_charge(70u);
}

static void control(void)
{
    if (!branches(16u, gen_load(PLAYER_MODE, 2) != TAILS_ALONE, 8u) && starts_debug()) {
        if (branches(16u, !(gen_load(PAD, 1) & HOLDS_C), 8u)) return;
        gen_store(DEBUG_PLACEMENT, 2, test(2, 2u));
        gen_native_charge(16u);
        return;
    }
    test(2, 0u);
    if (needs_cpu() && !branches(12u, gen_load(TWO_PLAYERS, 2), 8u)) {
        call(0x1457Eu, CONTROL_BY_CPU);
    }
    if (branches(16u, !(mine(CONTROL, 1) & 1u), 8u)) move_by_mode();
    else be_held();
    wrap_position();
    enter(AFTER_DISPLAY);
    gen_native_charge(18u);
    if (!display()) return;
    leave();
    gen_native_charge(16u);
    call(0x145D6u, RECORD);
    call(0x145DAu, CHECK_WATER);
    show();
}

static void run_object(void)
{
    m68k.a[4] = SPEEDS;
    m68k.a[5] = CAMERA_SHIFT;
    m68k.a[6] = DUST;
    test(2, gen_load(DEBUG_PLACEMENT, 2));
    if (!branches(40u, gen_load(PLAYER_MODE, 2) != TAILS_ALONE, 8u)
        && !branches(12u, !gen_load(DEBUG_PLACEMENT, 2), 8u)) {
        m68k.pc = PLACE_WITH_DEBUG;
        return;
    }
    m68k.d[0] = mine(ROUTINE, 1);
    set_word(m68k.d[1], test(2, gen_load(ROUTINES + m68k.d[0], 2)));
    gen_native_charge(44u);
    if (m68k.d[0] == 0u) begin();
    else if (m68k.d[0] == RUNS) control();
    else m68k.pc = ROUTINES + (u32)(s32)(s16)m68k.d[1];
}

void Tails_HurtAndDeath(void);
void Tails_AnimateAndLoad(void);
void Tails_Water(void);

void Obj_Tails(void)
{
    switch (m68k.pc) {
    case PLACE_WITH_DEBUG: case HURT: case DEATH: case RESTART: case CAMERA_WAIT: case DROWNING:
        Tails_HurtAndDeath();
        return;
    case CHECK_WATER:
        Tails_Water();
        return;
    case ANIMATE_AND_LOAD:
        Tails_AnimateAndLoad();
        return;
    }
    if (m68k.pc != ENTRY_DISPLAY) run_object();
    else if (display()) gen_native_charge(16u);
}
