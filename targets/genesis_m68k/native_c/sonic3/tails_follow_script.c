/* The next step of a script of Tails, his roll, and the tails that trail behind him */
#include "s3_piece.h"

#define ROLL_SCRIPT 0x00016610u
#define FAST_ROLL_SCRIPT 0x00016615u
#define TAILS_SCRIPT 0x00016C7Au

enum { ENTRY_FOLLOW_SCRIPT = 0x0163B8, ENTRY_ANIMATE_SPECIALLY = 0x0164D0, ANGLE_OF = 0x00226C };
enum { RENDER_FLAGS = 4, X_SPEED = 0x18, Y_SPEED = 0x1A, GROUND_SPEED = 0x1C, ANIMATION = 0x20, FRAME = 0x22, STEP = 0x23 };
enum { FRAME_TIMER = 0x24, STATUS = 0x2A };
enum { FACES_LEFT = 1, FLIPS = 3 };
enum { END_REPEATS = 0xFF, END_GOES_BACK = 0xFE, END_CHANGES = 0xFD, FIRST_END = 0xF0 };
enum { FAST_ROLL = 0x600 };
enum { SLOWEST_ROLL = 0x400, FRAMES_PER_TAIL_STEP = 3 };

static void put_codes(u32 changed, u32 codes)
{
    m68k.sr = (u16)((m68k.sr & ~changed) | codes);
}

static u32 codes_of(u32 byte)
{
    return (byte >> 4 & N) | ((byte & 0xFFu) == 0u) * Z;
}

static void add_to(u32 offset, u32 more)
{
    u32 before = mine(offset, 1), all = before + more;
    set_mine(offset, 1, all);
    put_codes(CODES, codes_of(all) | (((before ^ all) & (more ^ all)) >> 6 & V) | (all >> 8 & 1u) * (X | C));
}

static u32 is_same_frame(u32 clocks_otherwise)
{
    if (!is_tick()) return 1u;
    add_to(FRAME_TIMER, 0u - 1u);
    return branches(16u, !(mine(FRAME_TIMER, 1) & BYTE_SIGN), clocks_otherwise);
}

static void show(u32 frame)
{
    set_byte(m68k.d[0], frame);
    set_mine(FRAME, 1, frame);
    add_to(STEP, 1u);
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
        set_byte(m68k.d[0], frame + 3u);
        put_codes(CODES, N);
    }
}

static void face(u32 flips)
{
    set_mine(RENDER_FLAGS, 1, (mine(RENDER_FLAGS, 1) & ~FLIPS) | flips);
}

static void face_as_player(void)
{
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
    u32 is_fast;
    measure_speed();
    gen_native_charge(mine(GROUND_SPEED, 2) & WORD_SIGN ? 24u : 22u);
    is_fast = branches(20u, (m68k.d[2] & 0xFFFFu) >= FAST_ROLL, 20u);
    m68k.a[1] = is_fast ? FAST_ROLL_SCRIPT : ROLL_SCRIPT;
    set_pace(SLOWEST_ROLL, 38u, 8u);
    face_as_player();
    gen_native_charge(66u);
    follow_script();
}

static void trail(void)
{
    u32 parent = m68k.a[2], is_left = mine(STATUS, 1) & FACES_LEFT, angle, flips;
    set_word(m68k.d[1], gen_load(parent + X_SPEED, 2));
    set_word(m68k.d[2], test(2, gen_load(parent + Y_SPEED, 2)));
    gen_native_charge(24u);
    call(0x1655Eu, ANGLE_OF);
    angle = (is_left ? m68k.d[0] + 0x80u : ~m68k.d[0]) + 0x10u;
    gen_native_charge(is_left ? 42u : 46u);
    flips = branches(8u, !(angle & BYTE_SIGN), 12u) ? 0u : FLIPS;
    set_byte(m68k.d[2], is_left ^ flips);
    face(is_left ^ flips);
    set_byte(m68k.d[3], (angle & 0xFFu) >> 3 & 0xCu);
    m68k.a[1] = TAILS_SCRIPT;
    set_mine(FRAME_TIMER, 1, FRAMES_PER_TAIL_STEP);
    gen_native_charge(110u);
    enter(0x165A4u);
    follow_script();
    leave();
    add_to(FRAME, m68k.d[3] & 0xFFu);
    gen_native_charge(32u);
}

static void animate_specially(void)
{
    if (is_same_frame(12u)) return;
    carry((m68k.d[0] & 0xFFu) == 0xFFu);
    set_byte(m68k.d[0], m68k.d[0] + 1u);
    if (branches(4u, m68k.d[0] & 0xFFu, 8u)) trail();
    else roll();
}

void Tails_FollowScript(void)
{
    if (m68k.pc == ENTRY_ANIMATE_SPECIALLY) animate_specially();
    else if (m68k.pc == ENTRY_FOLLOW_SCRIPT) follow_script();
    gen_native_charge(16u);
}
