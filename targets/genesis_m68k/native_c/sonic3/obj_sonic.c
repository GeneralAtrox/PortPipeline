/* Obj_Sonic: the first player's object, from its set-up to its picture, and the powers that run out */
#include "s3_player.h"

#define SPEEDS 0xFFFFF760u
#define CAMERA_SHIFT 0xFFFFEE2Cu
#define DUST 0xFFFFCC54u
#define ROUTINES 0x00011C10u
#define MODES 0x00011D9Au
#define SPRITES_OF_SONIC 0x00140FE0u
#define BUTTONS 0xFFFFF602u
#define PAD 0xFFFFF604u
#define TILTS 0xFFFFF768u
#define REVERTS_ANIMATION 0xFFFFF7C8u
#define LOCKS_CONTROLS 0xFFFFF7CAu
#define DEBUG_PLACEMENT 0xFFFFFE08u
#define IS_SUPER 0xFFFFFE19u
#define LAST_STAR_POST 0xFFFFFE2Au
#define SAVED_POSITION 0xFFFFFE2Eu
#define SAVED_ART 0xFFFFFE38u
#define BONUS_ENTRY 0xFFFFFE48u
#define SOUND_IS_KEPT 0xFFFFF7AAu
#define FRAME_COUNT 0xFFFFFE05u
#define LEVEL_MUSIC 0xFFFFFF90u
#define TWO_PLAYERS 0xFFFFFFD8u

enum { TOUCH_OBJECTS = 0x011168, SPEND_RINGS = 0x012A86, CHECK_WATER = 0x011F2C, RECORD = 0x011E70 };
enum { PLAY_MUSIC = 0x0015E2, CHANGE_TEMPO = 0x00164C, RESET_RECORD = 0x011EE0, ANIMATE = 0x01344C, LOAD_ART = 0x013A22, DRAW = 0x019240 };
enum { PLACE_WITH_DEBUG = 0x011BCA, ENTRY_DISPLAY = 0x011DA2, AFTER_DISPLAY = 0x011D4E };
enum { HURT = 0x013142, DEATH = 0x0131FE, CHECK_FALL = 0x013230, RESTART = 0x0133D4, CAMERA_WAIT = 0x0133E8 };
enum { DROWNING = 0x013404, ANIMATE_AND_LOAD = 0x013438 };
enum { RENDER_FLAGS = 4, ROUTINE = 5, HEIGHT = 6, PRIORITY = 8, ART = 0xA, SPRITES = 0xC, X_POSITION = 0x10 };
enum { Y_POSITION = 0x14, Y_RADIUS = 0x1E, ANIMATION = 0x20, LAST_ANIMATION = 0x21, STATUS = 0x2A, POWERS = 0x2B };
enum { AIR_LEFT = 0x2C, CONTROL = 0x2E, DOUBLE_JUMP = 0x2F, FLIPS_LEFT = 0x30, INVULNERABLE = 0x34 };
enum { INVINCIBLE = 0x35, HAS_SHOES = 0x36, CHARACTER = 0x38, TILT = 0x3A, NORMAL_Y_RADIUS = 0x44, SOLID_BITS = 0x46 };
enum { MODE_BITS = 6, HOLDS_C = 0x20, RUNS = 2, IS_INVINCIBLE = 2, IS_FAST = 4, LEAST_AIR = 12 };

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
    call(0x11DB0u, DRAW);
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
            call(0x11DE6u, PLAY_MUSIC);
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
    if (!branches(12u, !gen_load(IS_SUPER, 1), 8u)) set_speeds(0xA00u, 0x30u, 0x100u);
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

static void begin(void)
{
    set_mine(ROUTINE, 1, mine(ROUTINE, 1) + 2u);
    set_mine(Y_RADIUS, 2, 0x1309u);
    set_mine(NORMAL_Y_RADIUS, 2, 0x1309u);
    set_mine(SPRITES, 4, SPRITES_OF_SONIC);
    set_mine(PRIORITY, 2, 0x100u);
    set_mine(HEIGHT, 2, 0x1818u);
    set_mine(RENDER_FLAGS, 1, 4u);
    set_mine(CHARACTER, 1, 0u);
    set_speeds(0x600u, 0xCu, 0x80u);
    if (!branches(196u, gen_load(LAST_STAR_POST, 1), 8u)) {
        set_mine(ART, 2, 0x680u);
        set_mine(SOLID_BITS, 2, 0xC0Du);
        if (!branches(64u, gen_load(BONUS_ENTRY, 1) == 2u, 8u)) {
            gen_store(SAVED_POSITION, 2, mine(X_POSITION, 2));
            gen_store(SAVED_POSITION + 2u, 2, mine(Y_POSITION, 2));
            gen_store(SAVED_ART, 4, mine(ART, 2) << 16 | mine(SOLID_BITS, 2));
            gen_native_charge(80u);
        }
    }
    set_mine(FLIPS_LEFT, 2, 4u);
    gen_store(IS_SUPER, 1, 0u);
    set_mine(AIR_LEFT, 1, 30u);
    set_mine(X_POSITION, 2, mine(X_POSITION, 2) - 0x20u);
    set_mine(Y_POSITION, 2, sum(2, mine(Y_POSITION, 2), 4u));
    gen_native_charge(104u);
    call(0x11CCCu, RESET_RECORD);
    set_mine(X_POSITION, 2, mine(X_POSITION, 2) + 0x20u);
    set_mine(Y_POSITION, 2, difference(2, mine(Y_POSITION, 2), 4u));
    gen_native_charge(56u);
}

static void move_by_mode(void)
{
    m68k.d[0] = mine(STATUS, 1) & MODE_BITS;
    set_word(m68k.d[1], test(2, gen_load(MODES + m68k.d[0], 2)));
    gen_native_charge(38u);
    call_as_object(0x11D34u, MODES + (u32)(s32)(s16)m68k.d[1]);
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
        call(0x11D80u, ANIMATE);
        call(0x11D84u, LOAD_ART);
    }
    set_byte(m68k.d[0], test(1, mine(CONTROL, 1) & 0xA0u));
    if (!branches(20u, m68k.d[0] & 0xFFu, 8u) && is_tick()) call(0x11D92u, TOUCH_OBJECTS);
    gen_native_charge(16u);
}

static void control(void)
{
    if (starts_debug()) {
        set_codes(Z, gen_load(PAD, 1) & HOLDS_C, 0u);
        if (branches(16u, !(gen_load(PAD, 1) & HOLDS_C), 8u)) return;
        gen_store(DEBUG_PLACEMENT, 2, test(2, 2u));
        gen_native_charge(16u);
        return;
    }
    if (!branches(12u, gen_load(LOCKS_CONTROLS, 1), 8u)) {
        gen_store(BUTTONS, 2, gen_load(PAD, 2));
        gen_native_charge(20u);
    }
    if (branches(16u, !(mine(CONTROL, 1) & 1u), 8u)) {
        move_by_mode();
    } else {
        set_mine(DOUBLE_JUMP, 1, 0u);
        gen_native_charge(26u);
    }
    wrap_position();
    enter(AFTER_DISPLAY);
    gen_native_charge(18u);
    if (!display()) return;
    leave();
    gen_native_charge(16u);
    call(0x11D4Eu, SPEND_RINGS);
    call(0x11D52u, RECORD);
    call(0x11D56u, CHECK_WATER);
    show();
}

static void run_object(void)
{
    m68k.a[4] = SPEEDS;
    m68k.a[5] = CAMERA_SHIFT;
    m68k.a[6] = DUST;
    test(2, gen_load(DEBUG_PLACEMENT, 2));
    if (!branches(36u, !gen_load(DEBUG_PLACEMENT, 2), 8u)) {
        m68k.pc = PLACE_WITH_DEBUG;
        return;
    }
    m68k.d[0] = mine(ROUTINE, 1);
    set_word(m68k.d[1], gen_load(ROUTINES + m68k.d[0], 2));
    set_codes(CODES_BUT_X, m68k.d[1] << 16, 0u);
    gen_native_charge(44u);
    if (m68k.d[0] == 0u) begin();
    else if (m68k.d[0] == RUNS) control();
    else m68k.pc = ROUTINES + (u32)(s32)(s16)m68k.d[1];
}

void Sonic_HurtAndDeath(void);
void Sonic_WaterAndSuper(void);
void Sonic_FallAndAnimate(void);

void Obj_Sonic(void)
{
    switch (m68k.pc) {
    case PLACE_WITH_DEBUG: case HURT: case DEATH: case RESTART: case CAMERA_WAIT: case DROWNING:
        Sonic_HurtAndDeath();
        return;
    case CHECK_WATER: case SPEND_RINGS:
        Sonic_WaterAndSuper();
        return;
    case CHECK_FALL: case ANIMATE_AND_LOAD:
        Sonic_FallAndAnimate();
        return;
    }
    if (m68k.pc != ENTRY_DISPLAY) run_object();
    else if (display()) gen_native_charge(16u);
}
