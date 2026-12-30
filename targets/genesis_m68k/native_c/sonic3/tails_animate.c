/* Animate_Tails: the picture of his that is due, by script, or by speed and slope. The scripts' timers count the
 * console's frames */
#include "s3_piece.h"

#define SCRIPTS 0x000165AAu
#define WALK_SCRIPT 0x000165FCu
#define RUN_SCRIPT 0x00016606u
#define PUSH_SCRIPT 0x0001661Au
#define FAST_RUN_SCRIPT 0x000166F6u

enum { ENTRY_WITH_SCRIPTS = 0x016370, TUMBLE = 0x01360C, FOLLOW_SCRIPT = 0x0163B8, KEEP_FRAME = 0x0163D0, ANIMATE_SPECIALLY = 0x0164D0 };
enum { RENDER_FLAGS = 4, GROUND_SPEED = 0x1C, ANIMATION = 0x20, LAST_ANIMATION = 0x21, FRAME = 0x22, STEP = 0x23 };
enum { FRAME_TIMER = 0x24, ANGLE = 0x26, FLIP_ANGLE = 0x27, STATUS = 0x2A, POWERS = 0x2B, FLIP_TYPE = 0x2D };
enum { FACES_LEFT = 1, IS_PUSHING = 0x20, FLIPS = 3, HAS_SLIPPED = 0x80 };
enum { END_REPEATS = 0xFF, IS_WALK = 0xFF };
enum { FASTEST_WALK = 0x600, FASTEST_RUN = 0x700 };
enum { SLOWEST_WALK = 0x800, SLOWEST_PUSH = 0x800 };

static void put_codes(u32 changed, u32 codes)
{
    m68k.sr = (u16)((m68k.sr & ~changed) | codes);
}

static u32 codes_of(u32 byte)
{
    return (byte >> 4 & N) | ((byte & 0xFFu) == 0u) * Z;
}

static void step_byte(u32 offset, u32 is_forward)
{
    u32 before = mine(offset, 1), after = is_forward ? before + 1u : before - 1u;
    u32 turns = is_forward ? ~before & after : before & ~after;
    set_mine(offset, 1, after);
    put_codes(CODES, codes_of(after) | (turns >> 6 & V) | (after >> 8 & 1u) * (X | C));
}

static u32 is_same_frame(u32 clocks_otherwise)
{
    if (!is_tick()) return 1u;
    step_byte(FRAME_TIMER, 0u);
    return branches(16u, !(mine(FRAME_TIMER, 1) & BYTE_SIGN), clocks_otherwise);
}

static void restart_script(void)
{
    set_mine(STEP, 1, 0u);
    set_byte(m68k.d[0], gen_load(m68k.a[1] + 1u, 1));
}

static void face(u32 flips)
{
    set_mine(RENDER_FLAGS, 1, (mine(RENDER_FLAGS, 1) & ~FLIPS) | flips);
}

static void face_as_player(void)
{
    set_byte(m68k.d[1], mine(STATUS, 1) & FACES_LEFT);
    face(mine(STATUS, 1) & FACES_LEFT);
    put_codes(CODES_BUT_X, codes_of(mine(RENDER_FLAGS, 1)));
}

static void set_pace(u32 slowest, u32 clocks_per_shift, u32 shift)
{
    set_word(m68k.d[2], slowest - m68k.d[2]);
    if (!branches(8u, !(m68k.d[2] & WORD_SIGN), 8u)) {
        m68k.d[2] = 0u;
        gen_native_charge(4u);
    }
    put_codes(X, (m68k.d[2] >> (shift - 1u) & 1u) * X);
    set_word(m68k.d[2], (m68k.d[2] & 0xFFFFu) >> shift);
    set_mine(FRAME_TIMER, 1, m68k.d[2]);
    gen_native_charge(clocks_per_shift);
}

static void measure_speed(void)
{
    u32 speed = mine(GROUND_SPEED, 2);
    set_word(m68k.d[2], speed & WORD_SIGN ? 0u - speed : speed);
}

static u32 leave_to(u32 target)
{
    m68k.pc = target;
    return 0u;
}

static u32 push(void)
{
    if (is_same_frame(12u)) return leave_to(KEEP_FRAME);
    measure_speed();
    gen_native_charge(mine(GROUND_SPEED, 2) & WORD_SIGN ? 22u : 24u);
    set_pace(SLOWEST_PUSH, 42u, 6u);
    m68k.a[1] = PUSH_SCRIPT;
    face_as_player();
    gen_native_charge(66u);
    return leave_to(FOLLOW_SCRIPT);
}

static void choose_gait(u32 speed)
{
    u32 facing = m68k.d[0];
    if (branches(32u, speed < FASTEST_WALK, 8u)) {
        m68k.a[1] = WALK_SCRIPT;
        facing *= 4u;
    } else if (branches(28u, speed < FASTEST_RUN, 8u)) {
        m68k.a[1] = RUN_SCRIPT;
        facing *= 2u;
    } else {
        m68k.a[1] = FAST_RUN_SCRIPT;
        gen_native_charge(16u);
    }
    set_byte(m68k.d[3], facing);
}

static void walk(void)
{
    u32 step = mine(STEP, 1);
    choose_gait(m68k.d[2] & 0xFFFFu);
    m68k.d[1] = step;
    set_byte(m68k.d[0], gen_load(m68k.a[1] + 1u + step, 1));
    if (!branches(38u, (m68k.d[0] & 0xFFu) != END_REPEATS, 8u)) {
        restart_script();
        gen_native_charge(28u);
    }
    set_mine(FRAME, 1, m68k.d[0] + m68k.d[3]);
    gen_native_charge(28u);
    if (is_same_frame(8u)) return;
    set_pace(SLOWEST_WALK, 34u, 8u);
    step_byte(STEP, 1u);
    gen_native_charge(20u);
}

static u32 walk_or_push(void)
{
    u32 angle = mine(ANGLE, 1), is_left = mine(STATUS, 1) & FACES_LEFT, is_inverted;
    if (!branches(16u, angle & BYTE_SIGN, 8u) && !branches(0u, !angle, 12u)) angle -= 1u;
    if (!branches(20u, is_left, 12u)) angle = ~angle;
    angle = (angle + 0x10u) & 0xFFu;
    set_byte(m68k.d[0], angle);
    is_inverted = !branches(8u, !(angle & BYTE_SIGN), 12u);
    m68k.d[1] = is_inverted ? FLIPS : 0u;
    set_byte(m68k.d[2], is_left ^ m68k.d[1]);
    face(m68k.d[2] & 0xFFu);
    if (branches(56u, mine(STATUS, 1) & IS_PUSHING, 12u)) return push();
    set_byte(m68k.d[0], angle >> 4 & 6u);
    measure_speed();
    gen_native_charge(mine(GROUND_SPEED, 2) & WORD_SIGN ? 46u : 44u);
    if (!branches(12u, !(mine(POWERS, 1) & HAS_SLIPPED), 16u)) set_word(m68k.d[2], 2u * m68k.d[2]);
    walk();
    return 1u;
}

static void change_animation(u32 animation)
{
    set_mine(LAST_ANIMATION, 1, animation);
    set_mine(STEP, 1, 0u);
    set_mine(FRAME_TIMER, 1, 0u);
    set_mine(STATUS, 1, mine(STATUS, 1) & ~IS_PUSHING);
    gen_native_charge(64u);
}

static u32 tumbles(void)
{
    m68k.d[0] = 0u;
    put_codes(CODES_BUT_X, codes_of(mine(FLIP_TYPE, 1)));
    if (branches(16u, mine(FLIP_TYPE, 1) & BYTE_SIGN, 12u)) return 1u;
    m68k.d[0] = mine(FLIP_ANGLE, 1);
    put_codes(CODES_BUT_X, codes_of(m68k.d[0]));
    return branches(12u, m68k.d[0], 12u);
}

static u32 animate(void)
{
    u32 animation = mine(ANIMATION, 1), kind;
    if (!branches(28u, animation == mine(LAST_ANIMATION, 1), 8u)) change_animation(animation);
    m68k.a[1] += (u32)(s32)(s16)gen_load(m68k.a[1] + 2u * animation, 2);
    kind = gen_load(m68k.a[1], 1);
    m68k.d[0] = ((2u * animation) & 0xFF00u) | kind;
    if (!branches(30u, kind & BYTE_SIGN, 8u)) {
        face_as_player();
        gen_native_charge(56u);
        if (is_same_frame(8u)) return leave_to(KEEP_FRAME);
        set_mine(FRAME_TIMER, 1, kind);
        put_codes(CODES_BUT_X, codes_of(kind));
        gen_native_charge(12u);
        return leave_to(FOLLOW_SCRIPT);
    }
    set_byte(m68k.d[0], kind + 1u);
    put_codes(CODES, kind == IS_WALK ? X : N);
    if (branches(4u, kind != IS_WALK, 12u)) return leave_to(ANIMATE_SPECIALLY);
    return tumbles() ? leave_to(TUMBLE) : walk_or_push();
}

void Tails_FollowScript(void);

void Tails_Animate(void)
{
    if (m68k.pc == FOLLOW_SCRIPT || m68k.pc == KEEP_FRAME || m68k.pc == ANIMATE_SPECIALLY) {
        Tails_FollowScript();
        return;
    }
    if (m68k.pc != ENTRY_WITH_SCRIPTS) {
        m68k.a[1] = SCRIPTS;
        gen_native_charge(12u);
    }
    if (animate()) gen_native_charge(16u);
}
