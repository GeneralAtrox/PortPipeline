/* Animate_Sonic: the picture of his that is due, by script, by speed and slope, or by the angle of a tumble. The
 * scripts' timers count the console's frames */
#include "s3_piece.h"

#define ENTRY_TUMBLE 0x0001360Cu
#define FIRST_TUMBLE_FRAMES 0x0001367Eu
#define SCRIPTS 0x00013814u
#define WALK_SCRIPT 0x0001385Cu
#define RUN_SCRIPT 0x00013866u
#define ROLL_SCRIPT 0x00013870u
#define FAST_ROLL_SCRIPT 0x0001387Au
#define PUSH_SCRIPT 0x00013884u
#define SUPER_SCRIPTS 0x000139A8u
#define SUPER_WALK_SCRIPT 0x000139E8u
#define SUPER_RUN_SCRIPT 0x000139F2u
#define SUPER_PUSH_SCRIPT 0x000139FCu
#define IS_SUPER 0xFFFFFE19u
#define FASTEST_WALK 0x600u
#define FASTEST_SUPER_WALK 0x800u

enum { RENDER_FLAGS = 4, GROUND_SPEED = 0x1C, ANIMATION = 0x20, LAST_ANIMATION = 0x21, FRAME = 0x22, STEP = 0x23 };
enum { FRAME_TIMER = 0x24, ANGLE = 0x26, FLIP_ANGLE = 0x27, STATUS = 0x2A, POWERS = 0x2B, FLIP_TYPE = 0x2D };
enum { FACES_LEFT = 1, IS_PUSHING = 0x20, UPSIDE_DOWN = 2, FLIPS = 3, HAS_SLIPPED = 0x80, FLIPS_BACK = 0x80 };
enum { END_REPEATS = 0xFF, END_GOES_BACK = 0xFE, END_CHANGES = 0xFD, FIRST_END = 0xFC, IS_WALK = 0xFF };
enum { FAST_ROLL = 0x600 };
enum { SLOWEST_WALK = 0x800, SLOWEST_ROLL = 0x400, SLOWEST_PUSH = 0x800 };
enum { ANGLE_PER_FRAME = 22, FULL_TUMBLE = 0x8F, FORWARD_FRAMES = 0x31 };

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

static void show(u32 frame)
{
    set_byte(m68k.d[0], frame);
    set_mine(FRAME, 1, frame);
    step_byte(STEP, 1u);
    gen_native_charge(28u);
}

static void restart_script(void)
{
    set_mine(STEP, 1, 0u);
    set_byte(m68k.d[0], gen_load(m68k.a[1] + 1u, 1));
}

static void follow_script(void)
{
    u32 step = mine(STEP, 1);
    u32 frame = gen_load(m68k.a[1] + 1u + step, 1);
    u32 back;
    m68k.d[1] = step;
    set_byte(m68k.d[0], frame);
    if (!branches(38u, frame >= FIRST_END, 8u)) {
        show(frame);
    } else if (!branches(4u, frame != END_REPEATS, 8u)) {
        restart_script();
        gen_native_charge(38u);
        show(m68k.d[0]);
    } else if (!branches(4u, frame != END_GOES_BACK, 8u)) {
        back = gen_load(m68k.a[1] + 2u + step, 1);
        set_mine(STEP, 1, step - back);
        set_byte(m68k.d[1], step - back);
        gen_native_charge(58u);
        show(gen_load(m68k.a[1] + 1u + m68k.d[1], 1));
    } else if (!branches(4u, frame != END_CHANGES, 8u)) {
        set_mine(ANIMATION, 1, gen_load(m68k.a[1] + 2u + step, 1));
        set_byte(m68k.d[0], 0u);
        put_codes(CODES, codes_of(mine(ANIMATION, 1)) | X);
        gen_native_charge(22u);
    } else {
        set_byte(m68k.d[0], 0xFFu);
        put_codes(CODES, N);
    }
}

static void face(u32 flips)
{
    set_mine(RENDER_FLAGS, 1, (mine(RENDER_FLAGS, 1) & ~FLIPS) | flips);
}

static void face_as_player(void)
{
    set_byte(m68k.d[1], mine(STATUS, 1) & FACES_LEFT);
    face(mine(STATUS, 1) & FACES_LEFT);
}

static void set_pace(u32 slowest, u32 clocks_per_shift, u32 shift)
{
    set_word(m68k.d[2], slowest - m68k.d[2]);
    if (!branches(8u, !(m68k.d[2] & WORD_SIGN), 8u)) {
        m68k.d[2] = 0u;
        gen_native_charge(4u);
    }
    set_word(m68k.d[2], (m68k.d[2] & 0xFFFFu) >> shift);
    set_mine(FRAME_TIMER, 1, m68k.d[2]);
    gen_native_charge(clocks_per_shift);
}

static void measure_speed(void)
{
    u32 speed = mine(GROUND_SPEED, 2);
    set_word(m68k.d[2], speed & WORD_SIGN ? 0u - speed : speed);
}

static void roll(void)
{
    if (is_same_frame(12u)) return;
    measure_speed();
    gen_native_charge(mine(GROUND_SPEED, 2) & WORD_SIGN ? 24u : 22u);
    u32 is_fast = branches(20u, (m68k.d[2] & 0xFFFFu) >= FAST_ROLL, 20u);
    m68k.a[1] = is_fast ? FAST_ROLL_SCRIPT : ROLL_SCRIPT;
    set_pace(SLOWEST_ROLL, 38u, 8u);
    face_as_player();
    gen_native_charge(66u);
    follow_script();
}

static void push(void)
{
    if (is_same_frame(12u)) return;
    measure_speed();
    gen_native_charge(mine(GROUND_SPEED, 2) & WORD_SIGN ? 22u : 24u);
    set_pace(SLOWEST_PUSH, 30u, 6u);
    u32 is_super = !branches(24u, !gen_load(IS_SUPER, 1), 20u);
    m68k.a[1] = is_super ? SUPER_PUSH_SCRIPT : PUSH_SCRIPT;
    face_as_player();
    gen_native_charge(66u);
    follow_script();
}

static void choose_gait(u32 speed)
{
    u32 is_super = gen_load(IS_SUPER, 1);
    u32 is_running = speed >= (is_super ? FASTEST_SUPER_WALK : FASTEST_WALK);
    u32 facing = m68k.d[0];
    gen_native_charge(is_super ? 22u : 20u);
    if (is_running) {
        m68k.a[1] = is_super ? SUPER_RUN_SCRIPT : RUN_SCRIPT;
        facing *= 2u;
        gen_native_charge(30u);
    } else {
        m68k.a[1] = is_super ? SUPER_WALK_SCRIPT : WALK_SCRIPT;
        facing *= 4u;
        gen_native_charge(is_super ? 54u : 44u);
    }
    set_byte(m68k.d[3], facing);
}

static void walk(void)
{
    u32 step = mine(STEP, 1);
    choose_gait(m68k.d[2] & 0xFFFFu);
    m68k.d[1] = step;
    set_byte(m68k.d[0], gen_load(m68k.a[1] + 1u + step, 1));
    if (!branches(46u, (m68k.d[0] & 0xFFu) != END_REPEATS, 8u)) {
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

static void walk_or_push(void)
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
    if (branches(56u, mine(STATUS, 1) & IS_PUSHING, 12u)) {
        push();
        return;
    }
    set_byte(m68k.d[0], angle >> 4 & 6u);
    measure_speed();
    gen_native_charge(mine(GROUND_SPEED, 2) & WORD_SIGN ? 46u : 44u);
    if (!branches(12u, !(mine(POWERS, 1) & HAS_SLIPPED), 16u)) set_word(m68k.d[2], 2u * m68k.d[2]);
    walk();
}

static u32 is_upside_down(u32 type, u32 is_left)
{
    if (type == 1u) return 0u;
    if (type == 2u) return is_left;
    if (type) return !is_left;
    if (is_left) return 1u;
    u32 is_back = mine(FLIP_TYPE, 1) & FLIPS_BACK;
    gen_native_charge(is_back ? 30u : 22u);
    return is_back;
}

static void divide_angle(void)
{
    u32 quotient = m68k.d[0] / ANGLE_PER_FRAME, clocks = 136u, bits;
    if (quotient > 0xFFFFu) {
        gen_native_charge(10u);
        return;
    }
    for (bits = quotient >> 1; bits; bits >>= 1) clocks -= 2u * (bits & 1u);
    m68k.d[0] = (m68k.d[0] % ANGLE_PER_FRAME) << 16 | quotient;
    gen_native_charge(clocks);
}

static void tumble(void)
{
    u32 type = mine(FLIP_TYPE, 1) & 0x7Fu, is_left = mine(STATUS, 1) & FACES_LEFT;
    u32 first = type ? gen_load(FIRST_TUMBLE_FRAMES + type, 1) : FORWARD_FRAMES;
    u32 is_inverted = is_upside_down(type, is_left);
    u32 angle = mine(FLIP_ANGLE, 1);
    if (type) set_byte(m68k.d[3], first);
    gen_native_charge(type == 0u ? 28u : type == 1u ? 60u : type == 2u ? 78u : 80u);
    m68k.d[1] = 0u;
    set_byte(m68k.d[2], is_left);
    face(is_inverted ? is_left | UPSIDE_DOWN : is_left);
    gen_native_charge(is_left ? 66u : 64u);
    if (is_left | is_inverted) gen_native_charge(20u);
    set_byte(m68k.d[0], is_inverted ? FULL_TUMBLE - angle : type == 1u ? angle - 8u : angle + 11u);
    gen_native_charge(is_inverted ? 16u : 12u);
    divide_angle();
    first += m68k.d[0] & 0xFFu;
    set_byte(m68k.d[0], first);
    set_mine(FRAME, 1, first);
    set_mine(FRAME_TIMER, 1, 0u);
    put_codes(CODES, Z | (first >> 8) * X);
    gen_native_charge(type ? 32u : 36u);
}

static void change_animation(u32 animation)
{
    set_mine(LAST_ANIMATION, 1, animation);
    set_mine(STEP, 1, 0u);
    set_mine(FRAME_TIMER, 1, 0u);
    set_mine(STATUS, 1, mine(STATUS, 1) & ~IS_PUSHING);
    gen_native_charge(64u);
}

static void animate(void)
{
    u32 scripts = gen_load(IS_SUPER, 1) ? SUPER_SCRIPTS : SCRIPTS;
    u32 animation = mine(ANIMATION, 1), kind;
    gen_native_charge(scripts == SUPER_SCRIPTS ? 44u : 34u);
    if (!branches(28u, animation == mine(LAST_ANIMATION, 1), 8u)) change_animation(animation);
    m68k.a[1] = scripts + (u32)(s32)(s16)gen_load(scripts + 2u * animation, 2);
    kind = gen_load(m68k.a[1], 1);
    m68k.d[0] = ((2u * animation) & 0xFF00u) | kind;
    if (!branches(30u, kind & BYTE_SIGN, 8u)) {
        face_as_player();
        gen_native_charge(56u);
        if (is_same_frame(8u)) return;
        set_mine(FRAME_TIMER, 1, kind);
        gen_native_charge(12u);
        follow_script();
        return;
    }
    if (branches(4u, kind != IS_WALK, 12u)) {
        set_byte(m68k.d[0], kind + 1u);
        roll();
        return;
    }
    m68k.d[0] = 0u;
    if (branches(16u, mine(FLIP_TYPE, 1) & BYTE_SIGN, 12u) || branches(12u, mine(FLIP_ANGLE, 1), 12u)) tumble();
    else walk_or_push();
}

void Sonic_Animate(void)
{
    if (m68k.pc == ENTRY_TUMBLE) tumble();
    else animate();
    gen_native_charge(16u);
}
