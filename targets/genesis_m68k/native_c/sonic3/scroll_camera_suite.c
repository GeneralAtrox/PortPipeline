/* The camera follows the players: left and right, up and down, with the zone's camera events and the moving lower edge */
#include "s3_piece.h"

#define PLAYER_1 0xFFFFB000u
#define PLAYER_2 0xFFFFB04Au
#define POSITIONS_OF_PLAYER_1 0xFFFFE500u
#define POSITIONS_OF_PLAYER_2 0xFFFFE400u
#define SCROLL_X_1 0xFFFFEE00u
#define SCROLL_Y_1 0xFFFFEE02u
#define SCROLL_X_2 0xFFFFEE04u
#define SCROLL_Y_2 0xFFFFEE06u
#define IS_HELD_1 0xFFFFEE0Au
#define IS_HELD_2 0xFFFFEE0Bu
#define TARGET_MAX_Y 0xFFFFEE12u
#define LIMITS_1 0xFFFFEE14u
#define MIN_Y 0xFFFFEE18u
#define MAX_Y 0xFFFFEE1Au
#define LIMITS_2 0xFFFFEE1Cu
#define DELAY_1 0xFFFFEE24u
#define DELAY_2 0xFFFFEE28u
#define VIEW_HEIGHT_1 0xFFFFEE2Cu
#define VIEW_HEIGHT_2 0xFFFFEE2Eu
#define IS_LEVEL_FROZEN 0xFFFFEE30u
#define MAX_Y_IS_MOVING 0xFFFFEE32u
#define SCROLLS_FAST 0xFFFFEE39u
#define CAMERA_X_2 0xFFFFEE60u
#define CAMERA_Y_2 0xFFFFEE64u
#define CAMERA_X_1 0xFFFFEE78u
#define CAMERA_Y_1 0xFFFFEE7Cu
#define X_WRAP 0xFFFFEEA8u
#define Y_WRAP 0xFFFFEEAAu
#define IS_PLAYER_RESTARTING 0xFFFFF623u
#define ZONE_AND_ACT 0xFFFFFE10u
#define GAME_MODE 0xFFFFFF08u
#define IS_VERSUS 0xFFFFFFD8u
#define CAMERA_EVENTS 0x0001A8A8u

enum { ENTRY_SCROLL_X = 0x01A55A, ENTRY_SCROLL_Y = 0x01A5D0, ENTRY_SCROLL_X_WRAPPED = 0x01A6EA };
enum { SIGN = 0x80 };
enum { X_POSITION = 0x10, Y_POSITION = 0x14, GROUND_SPEED = 0x1C, STATUS = 0x2A, IN_AIR = 2, IS_ROLLING = 4 };
enum { MAX_X_LIMIT = 2, MIN_Y_LIMIT = 4, MAX_Y_LIMIT = 6, POSITION_INDEX = 2 };
enum { LEFT_EDGE = 0x90, DEAD_ZONE = 0x10, NORMAL_VIEW_HEIGHT = 0x60, ENDLESS = 0xFF00 };

static s32 as_signed(u32 word)
{
    return (s32)(s16)word;
}

static void put_codes(u32 changed, u32 codes)
{
    m68k.sr = (u16)((m68k.sr & ~changed) | codes);
}

static u32 codes_of(u32 value, u32 sign)
{
    return (value & sign ? N : 0u) | (value & (2u * sign - 1u) ? 0u : Z);
}

/* A spin dash holds the camera back: it goes where the player was some frames ago, and those become fewer. Between the
 * console's frames the player's places in the passes tell where that is. */
static u32 past_x(u32 delay)
{
    s32 hz = (s32)gen_sim_hz(), since = (s32)(S3->phase + gen_native_hz());
    if (is_tick()) since -= hz;
    s32 passes = ((s32)delay * hz - since) / (s32)gen_native_hz();
    return S3->past_x[(S3->past - 1 - (passes < 0 ? 0 : passes)) & (S3_PAST - 1)];
}

static u32 is_restarting(void)
{
    u32 flag = gen_load(IS_PLAYER_RESTARTING, 1);
    set_word(m68k.d[4], gen_load(m68k.a[1], 2));
    put_codes(CODES_BUT_X, codes_of(flag, SIGN));
    return branches(36u, flag, 8u);
}

static void find_player_x(void)
{
    u32 delay = gen_load(m68k.a[5], 2);
    set_word(m68k.d[1], delay);
    set_word(m68k.d[0], gen_load(m68k.a[0] + X_POSITION, 2));
    if (branches(delay ? 8u : 20u, !delay, 98u)) return;
    if (is_tick()) delay = (delay - 0x100u) & 0xFFFFu;
    gen_store(m68k.a[5], 2, delay);
    m68k.d[1] = (4u * (delay >> 8) + 4u) & 0xFFu;
    delay = gen_load(m68k.a[5] + POSITION_INDEX, 2);
    delay = (delay & 0xFF00u) | ((delay - m68k.d[1]) & 0xFFu);
    set_word(m68k.d[0], gen_load(m68k.a[6] + (u32)as_signed(delay), 2) & 0x7FFFu);
    if (s3_shares) set_word(m68k.d[0], past_x(gen_load(m68k.a[5], 1)) & 0x7FFFu);
}

static void stay(void)
{
    gen_store(m68k.a[4], 2, 0u);
    put_codes(CODES_BUT_X, Z);
    gen_native_charge(12u);
}

static u32 moves_left(u32 distance, u32 fastest)
{
    u32 beyond = distance - LEFT_EDGE;
    set_word(m68k.d[0], beyond);
    if (!branches(8u, as_signed(distance) < LEFT_EDGE, 8u)) return 0u;
    if (!branches(16u, as_signed(beyond) > -(s32)fastest, 16u)) set_word(m68k.d[0], 0u - fastest);
    set_word(m68k.d[0], m68k.d[0] + gen_load(m68k.a[1], 2));
    return 1u;
}

static u32 moves_right(u32 fastest)
{
    u32 beyond = (m68k.d[0] - DEAD_ZONE) & 0xFFFFu;
    u32 moves = branches(8u, as_signed(m68k.d[0]) >= DEAD_ZONE, 8u);
    set_word(m68k.d[0], beyond);
    put_codes(X, X);
    if (!moves) return 0u;
    if (!branches(16u, beyond < fastest, 16u)) set_word(m68k.d[0], fastest);
    set_word(m68k.d[0], m68k.d[0] + gen_load(m68k.a[1], 2));
    return moves;
}

static void note_scroll_x(void)
{
    u32 moved = m68k.d[0] - gen_load(m68k.a[1], 2);
    set_word(m68k.d[1], moved << 8);
    gen_store(m68k.a[4], 2, moved << 8);
    put_codes(CODES_BUT_X | X, codes_of(moved << 8, WORD_SIGN) | (moved & 0x100u ? X : 0u));
}

static void scroll_x(void)
{
    u32 limit = gen_load(m68k.a[2], 2);
    if (is_restarting()) return;
    find_player_x();
    gen_native_charge(8u);
    if (moves_left((m68k.d[0] - gen_load(m68k.a[1], 2)) & 0xFFFFu, (u32)share(0x18))) {
        if (!branches(8u, as_signed(m68k.d[0]) > as_signed(limit), 26u)) set_word(m68k.d[0], limit);
    } else if (moves_right((u32)share(0x18))) {
        limit = gen_load(m68k.a[2] + MAX_X_LIMIT, 2);
        if (!branches(12u, as_signed(m68k.d[0]) < as_signed(limit), 20u)) set_word(m68k.d[0], limit);
    } else {
        stay();
        return;
    }
    note_scroll_x();
    gen_store(m68k.a[1], 2, m68k.d[0]);
    gen_native_charge(50u);
}

static void scroll_x_wrapped(void)
{
    if (is_restarting()) return;
    find_player_x();
    set_word(m68k.d[2], gen_load(X_WRAP, 2));
    gen_native_charge(24u);
    if (moves_left((m68k.d[0] - gen_load(m68k.a[1], 2)) & m68k.d[2] & 0xFFFFu, 0x10u)) {
        gen_native_charge(10u);
    } else if (!moves_right(0x10u)) {
        stay();
        return;
    }
    note_scroll_x();
    set_word(m68k.d[0], m68k.d[0] & m68k.d[2]);
    put_codes(X, (m68k.d[0] & 0xFFFFu) + 0x400u > 0xFFFFu ? X : 0u);
    set_word(m68k.d[0], m68k.d[0] + 0x400u);
    gen_store(m68k.a[1], 2, m68k.d[0]);
    gen_native_charge(62u);
}

static void keep_above_bottom(void)
{
    u32 limit = gen_load(m68k.a[2] + MAX_Y_LIMIT, 2);
    u32 row = m68k.d[1] & 0xFFFFu;
    if (branches(12u, as_signed(row) < as_signed(limit), 28u)) return;
    set_word(m68k.d[3], gen_load(Y_WRAP, 2) + 1u);
    if (branches(0u, row < (m68k.d[3] & 0xFFFFu), 30u)) {
        set_word(m68k.d[1], limit);
        gen_native_charge(12u);
    } else {
        set_word(m68k.d[1], row - m68k.d[3]);
        gen_store(m68k.a[1], 2, gen_load(m68k.a[1], 2) - m68k.d[3]);
    }
}

static void keep_below_top(void)
{
    u32 limit = gen_load(m68k.a[2] + MIN_Y_LIMIT, 2);
    if (branches(12u, as_signed(m68k.d[1]) > as_signed(limit), 8u)) return;
    if (branches(30u, as_signed(m68k.d[1]) > as_signed(ENDLESS), 8u)) set_word(m68k.d[1], limit);
    else set_word(m68k.d[1], m68k.d[1] & gen_load(Y_WRAP, 2));
}

static void place_camera_y(void)
{
    u32 before = gen_load(m68k.a[1], 4);
    u32 position = (m68k.d[1] << 16) | (m68k.d[1] >> 16);
    u32 moved = position - before;
    set_word(m68k.d[4], before >> 16);
    m68k.d[3] = (moved >> 8) | (moved << 24);
    gen_store(m68k.a[4], 2, m68k.d[3]);
    gen_store(m68k.a[1], 4, position);
    put_codes(CODES_BUT_X | X, Z | (position < before ? X : 0u));
    if (!branches(86u, !gen_load(IS_VERSUS, 2), 32u)) {
        set_word(m68k.d[1], m68k.d[1] & gen_load(Y_WRAP, 2));
        gen_store(m68k.a[1], 2, m68k.d[1]);
        put_codes(CODES_BUT_X, codes_of(m68k.d[1], WORD_SIGN));
    } else {
        m68k.d[1] = position;
    }
}

static void jump_to_player(void)
{
    m68k.d[1] = (m68k.d[0] + gen_load(m68k.a[1], 2)) & 0xFFFFu;
    if (branches(20u, as_signed(m68k.d[0]) >= 0, 22u)) keep_above_bottom();
    else keep_below_top();
}

static void approach_player(s32 speed)
{
    u32 position = gen_load(m68k.a[1], 4), step = (u32)share(speed * 256);
    s32 reach = (s32)(step >> 16);
    if (branches(16u, as_signed(m68k.d[0]) > reach, 8u)) {
        position += step;
        m68k.d[1] = (position << 16) | (position >> 16);
        gen_native_charge(46u);
        keep_above_bottom();
    } else if (branches(8u, as_signed(m68k.d[0]) < -reach, 18u)) {
        position -= step;
        m68k.d[1] = (position << 16) | (position >> 16);
        gen_native_charge(50u);
        keep_below_top();
    } else {
        jump_to_player();
    }
}

static u32 is_player_slow(void)
{
    u32 speed = gen_load(m68k.a[0] + GROUND_SPEED, 2);
    if (branches(12u, gen_load(SCROLLS_FAST, 1), 8u)) return 0u;
    if (!branches(12u, !(speed & WORD_SIGN), 12u)) speed = 0x10000u - speed;
    return !branches(8u, speed >= 0x800u, 8u);
}

static void follow_max_y(void)
{
    m68k.d[0] = 0u;
    gen_store(MAX_Y_IS_MOVING, 1, 0u);
    gen_native_charge(16u);
    jump_to_player();
}

static u32 follows_in_air(void)
{
    u32 lead = (m68k.d[0] + 0x20u) & 0xFFFFu;
    u32 offset = m68k.d[1] & 0xFFFFu;
    u32 is_far = branches(12u, lead < offset, 8u);
    lead = (lead - offset) & 0xFFFFu;
    set_word(m68k.d[0], is_far ? lead : lead - 0x40u);
    if (is_far || branches(8u, lead >= 0x40u, 8u)) {
        approach_player(0x1800);
        return 1u;
    }
    put_codes(X, X);
    if (!branches(12u, gen_load(MAX_Y_IS_MOVING, 1), 18u)) return 0u;
    follow_max_y();
    return 1u;
}

static u32 follows_on_ground(void)
{
    set_word(m68k.d[0], m68k.d[0] - m68k.d[1]);
    if (!branches(4u, m68k.d[0] & 0xFFFFu, 8u)) {
        put_codes(X, 0u);
        if (!branches(12u, gen_load(MAX_Y_IS_MOVING, 1), 8u)) return 0u;
        follow_max_y();
    } else if (branches(8u, (m68k.d[3] & 0xFFFFu) != NORMAL_VIEW_HEIGHT, 8u)) {
        approach_player(0x200);
    } else if (is_player_slow()) {
        approach_player(0x600);
    } else {
        approach_player(0x1800);
    }
    return 1u;
}

static void scroll_y(void)
{
    u32 status = gen_load(m68k.a[0] + STATUS, 1);
    u32 follows;
    set_word(m68k.d[0], gen_load(m68k.a[0] + Y_POSITION, 2) - gen_load(m68k.a[1], 2));
    m68k.d[1] = m68k.d[3] & 0xFFFFu;
    if (!branches(56u, gen_load(MIN_Y, 2) != ENDLESS, 20u)) set_word(m68k.d[0], m68k.d[0] & gen_load(Y_WRAP, 2));
    if (!branches(16u, !(status & IS_ROLLING), 12u)) set_word(m68k.d[0], m68k.d[0] - 5u);
    if (!branches(16u, !gen_load(IS_VERSUS, 2), 16u)) m68k.d[1] >>= 1;
    follows = branches(16u, !(status & IN_AIR), 8u) ? follows_on_ground() : follows_in_air();
    if (follows) place_camera_y();
    else stay();
}

static void aim(u32 camera, u32 limits, u32 scroll)
{
    m68k.a[1] = camera;
    m68k.a[2] = limits;
    m68k.a[4] = scroll;
}

static void follow_player_1(u32 is_versus)
{
    m68k.a[0] = PLAYER_1;
    m68k.a[5] = DELAY_1;
    m68k.a[6] = POSITIONS_OF_PLAYER_1;
    aim(CAMERA_X_1, LIMITS_1, SCROLL_X_1);
    if (is_versus) scroll_x_wrapped();
    else scroll_x();
    aim(CAMERA_Y_1, LIMITS_1, SCROLL_Y_1);
    set_word(m68k.d[3], gen_load(VIEW_HEIGHT_1, 2));
    if (!branches(136u, gen_load(GAME_MODE, 2) != 2u, 20u)) set_word(m68k.d[3], gen_load(VIEW_HEIGHT_2, 2));
    scroll_y();
}

static void follow_player_2(void)
{
    m68k.a[0] = PLAYER_2;
    m68k.a[5] = DELAY_2;
    m68k.a[6] = POSITIONS_OF_PLAYER_2;
    aim(CAMERA_X_2, LIMITS_2, SCROLL_X_2);
    scroll_x_wrapped();
    aim(CAMERA_Y_2, LIMITS_2, SCROLL_Y_2);
    set_word(m68k.d[3], gen_load(VIEW_HEIGHT_2, 2));
    gen_native_charge(120u);
    scroll_y();
}

static void run_camera_event(void)
{
    u32 zone = gen_load(ZONE_AND_ACT, 1);
    u32 act = gen_load(ZONE_AND_ACT + 1u, 1);
    m68k.d[0] = test(2, gen_load(CAMERA_EVENTS + ((4u * zone + 2u * (act & 1u)) & 0x3Eu), 2));
    carry(act & 0x40u);
    gen_native_charge(74u);
    if (is_tick()) call(0x1A84Eu, CAMERA_EVENTS + (u32)as_signed(m68k.d[0]));
}

static u32 step_of_max_y(u32 target, u32 limit)
{
    u32 row = gen_load(CAMERA_Y_1, 2);
    if (!branches(0u, target >= limit, 8u)) {
        set_word(m68k.d[0], row);
        if (!branches(28u, row <= target, 40u)) gen_store(MAX_Y, 2, row & ~1u);
        return 0xFFFEu;
    }
    row = (row + 8u) & 0xFFFFu;
    set_word(m68k.d[0], row);
    if (branches(32u, row < limit, 8u)) return 2u;
    return branches(16u, !(gen_load(PLAYER_1 + STATUS, 1) & IN_AIR), 16u) ? 2u : 8u;
}

static void move_max_y(void)
{
    u32 target = gen_load(TARGET_MAX_Y, 2);
    u32 limit = gen_load(MAX_Y, 2);
    m68k.d[1] = 2u;
    set_word(m68k.d[0], target - limit);
    put_codes(CODES_BUT_X | X, Z);
    if (!branches(44u, target == limit, 40u)) {
        m68k.d[1] = step_of_max_y(target, limit);
        limit = gen_load(MAX_Y, 2) + share_word(m68k.d[1]);
        gen_store(MAX_Y, 2, limit);
        gen_store(MAX_Y_IS_MOVING, 1, 1u);
        put_codes(CODES_BUT_X | X, limit > 0xFFFFu ? X : 0u);
    }
}

static void scroll_cameras(void)
{
    u32 is_frozen = gen_load(IS_LEVEL_FROZEN, 1);
    if (!branches(12u, !is_frozen, 24u)) {
        put_codes(CODES_BUT_X, codes_of(is_frozen, SIGN));
        return;
    }
    gen_store(SCROLL_X_1, 4, 0u);
    gen_store(SCROLL_X_2, 4, 0u);
    if (branches(76u, gen_load(IS_VERSUS, 2), 12u)) {
        if (!branches(12u, gen_load(IS_HELD_1, 1), 8u)) follow_player_1(1u);
        if (!branches(12u, gen_load(IS_HELD_2, 1), 8u)) follow_player_2();
    } else if (!branches(12u, gen_load(IS_HELD_1, 1), 8u)) {
        follow_player_1(0u);
    }
    run_camera_event();
    move_max_y();
}

void Scroll_Camera_Suite(void)
{
    if (m68k.pc == ENTRY_SCROLL_X) scroll_x();
    else if (m68k.pc == ENTRY_SCROLL_Y) scroll_y();
    else if (m68k.pc == ENTRY_SCROLL_X_WRAPPED) scroll_x_wrapped();
    else scroll_cameras();
}
