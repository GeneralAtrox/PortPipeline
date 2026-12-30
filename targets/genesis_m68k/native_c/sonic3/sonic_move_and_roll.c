/* Sonic on the ground: he walks, runs, skids, teeters, looks up and down, rolls, and stops at walls */
#include "s3_player.h"

#define BUTTONS 0xFFFFF602u
#define IS_SUPER 0xFFFFFE19u

enum { PLAY_SOUND = 0x00160A, COSINE_AND_SINE = 0x001FD4, ROOM_IN_FRONT = 0x010980 };
enum { FLOOR_BELOW = 0x010BF0, FLOOR_BELOW_POINT = 0x010BF4, ENTRY_ROLL = 0x012592 };
enum { HALF_WIDTH = 7, X_POSITION = 0x10, Y_POSITION = 0x14, X_SPEED = 0x18, Y_SPEED = 0x1A, GROUND_SPEED = 0x1C };
enum { Y_RADIUS = 0x1E, X_RADIUS = 0x1F, ANIMATION = 0x20, LAST_ANIMATION = 0x21, ANGLE = 0x26, STATUS = 0x2A };
enum { POWERS = 0x2B, AIR_LEFT = 0x2C, FLIP_TYPE = 0x2D, CONTROL = 0x2E, MOVE_LOCK = 0x32, LOOK_DELAY = 0x39 };
enum { RIGHT_TILT = 0x3A, LEFT_TILT = 0x3B, SPIN_DASH = 0x3D, STOOD_ON = 0x42 };
enum { DUST_ROUTINE = 5, DUST_FRAME = 0x22, SKID_ROUTINE = 6, SKID_FRAME = 0x15 };
enum { FACES_LEFT = 1, IS_ROLLING = 4, IS_ON_OBJECT = 8, IS_PUSHING = 0x20, IGNORES_WALLS = 0x40 };
enum { NORMAL_Y_RADIUS = 0x44, NORMAL_X_RADIUS = 0x45, HOLDS_UP = 1, HOLDS_DOWN = 2, HOLDS_LEFT = 4, HOLDS_RIGHT = 8 };
enum { WALKS = 0, RUNS = 1, ROLLS = 2, WAITS = 5, TEETERS = 6, LOOKS_UP = 7, DUCKS = 8, FALLS_OFF = 0xC, SKIDS = 0xD };
enum { EIGHTH_TURN = 0x20, QUARTER_TURN = 0x40, QUADRANT = 0xC0 };
enum { WALL_ON_LEFT = 0x40, WALL_ABOVE = 0x80, NO_FLOOR = 0xC, EDGE_TILT = 3, SKID_SOUND = 0x36, LEAST_AIR = 12 };
enum { CAMERA_TOP = 0xC8, CAMERA_BOTTOM = 8, FULL_LOOK_DELAY = 0x78 };
enum { SUPER_FRICTION = 0xC, ROLL_BRAKE = 0x20, FASTEST_ROLL = 0x1000, FORCED_ROLL = 0x400 };

static void face(u32 left)
{
    set_mine(STATUS, 1, (mine(STATUS, 1) & ~FACES_LEFT) | left);
    gen_native_charge(20u);
}

static u32 is_against(u32 left)
{
    u32 speed = mine(GROUND_SPEED, 2);
    set_word(m68k.d[0], speed);
    if (!left) return branches(12u, speed & WORD_SIGN, 8u);
    return !branches(12u, speed == 0u, 8u) && branches(0u, !(speed & WORD_SIGN), 8u);
}

static u32 is_short_of(u32 speed, u32 limit, u32 left)
{
    return left ? (s16)speed > (s16)limit : (s16)speed < (s16)limit;
}

static void set_ground_speed(u32 speed, u32 limit)
{
    u32 is_past = speed > 0xFFFFu;
    if (is_past) speed = limit;
    set_word(m68k.d[0], speed);
    set_mine(GROUND_SPEED, 2, test(2, speed));
    carry(is_past);
    gen_native_charge(is_past ? 32u : 26u);
}

static void brake(u32 left)
{
    if (left) set_ground_speed((m68k.d[0] & 0xFFFFu) - (m68k.d[4] & 0xFFFFu), 0xFF80u);
    else set_ground_speed((m68k.d[0] & 0xFFFFu) + (m68k.d[4] & 0xFFFFu), 0x80u);
}

static void skid(u32 left)
{
    set_byte(m68k.d[0], test(1, sum(1, mine(ANGLE, 1), EIGHTH_TURN) & QUADRANT));
    if (branches(28u, m68k.d[0] & QUADRANT, 8u)) return;
    if (branches(8u, is_short_of(m68k.d[0], left ? 0x400u : 0xFC00u, !left), 8u)) return;
    if (branches(12u, mine(FLIP_TYPE, 1) & BYTE_SIGN, 8u)) return;
    set_word(m68k.d[0], test(2, SKID_SOUND));
    gen_native_charge(8u);
    if (is_tick()) call(left ? 0x124E4u : 0x1256Au, PLAY_SOUND);
    set_mine(ANIMATION, 1, SKIDS);
    face(!left);
    if (branches(32u, mine(AIR_LEFT, 1) < LEAST_AIR, 8u)) return;
    gen_store(m68k.a[6] + DUST_ROUTINE, 1, SKID_ROUTINE);
    gen_store(m68k.a[6] + DUST_FRAME, 1, SKID_FRAME);
    gen_native_charge(32u);
}

static void accelerate(u32 left)
{
    u32 before = m68k.d[0], limit = left ? 0u - m68k.d[6] : m68k.d[6];
    u32 speed = left ? before - m68k.d[5] : before + m68k.d[5];
    u32 was_short = is_short_of(before, limit, left), word = before & 0xFFFFu, more = m68k.d[5] & 0xFFFFu;
    u32 crosses = left ? word < more : word + more > 0xFFFFu;
    if (left) set_word(m68k.d[1], limit);
    if (!branches(left ? 16u : 8u, is_short_of(speed, limit, left), 8u)) {
        speed = was_short ? limit : before;
        gen_native_charge(was_short ? 20u : 18u);
    } else if (left) crosses = m68k.d[6] & 0xFFFFu;
    set_word(m68k.d[0], speed);
    set_mine(GROUND_SPEED, 2, speed);
    set_mine(ANIMATION, 1, test(1, WALKS));
    carry(crosses);
    gen_native_charge(28u);
}

/* The original has a subroutine for each side, on foot and rolling. */
static void turn(u32 left, u32 rolls)
{
    static const u32 returns[2][2] = {{0x1214Eu, 0x12142u}, {0x125CEu, 0x125C2u}};
    u32 already_faces = (mine(STATUS, 1) & FACES_LEFT) == left;
    enter(returns[rolls][left]);
    gen_native_charge(18u);
    if (is_against(left)) {
        brake(left);
        if (!rolls) skid(left);
    } else if (rolls) {
        face(left);
        set_mine(ANIMATION, 1, ROLLS);
        gen_native_charge(16u);
    } else {
        face(left);
        if (!branches(0u, already_faces, 8u)) {
            set_mine(STATUS, 1, mine(STATUS, 1) & ~IS_PUSHING);
            set_mine(LAST_ANIMATION, 1, RUNS);
            gen_native_charge(36u);
        }
        accelerate(left);
    }
    leave();
    gen_native_charge(16u);
}

static void steer(u32 rolls)
{
    if (!branches(16u, !(gen_load(BUTTONS, 1) & HOLDS_LEFT), 8u)) turn(1u, rolls);
    if (!branches(16u, !(gen_load(BUTTONS, 1) & HOLDS_RIGHT), 8u)) turn(0u, rolls);
}

static u32 teeter(u32 left, u32 is_super)
{
    u32 turns = is_super || branches(16u, (mine(STATUS, 1) & FACES_LEFT) != left, 8u);
    if (turns) face(left);
    set_mine(ANIMATION, 1, TEETERS);
    gen_native_charge(16u + is_super * (left ? 10u : 20u));
    return turns;
}

static void lean(u32 is_near)
{
    if (branches(8u, is_near, 12u)) return;
    set_mine(ANIMATION, 1, FALLS_OFF);
    gen_native_charge(26u);
}

static u32 teeters_on_object(void)
{
    u32 object = (u32)(s32)(s16)mine(STOOD_ON, 2), is_super, otherwise, left;
    m68k.a[1] = object;
    if (branches(24u, gen_load(object + STATUS, 1) & BYTE_SIGN, 12u)) return 0u;
    m68k.d[1] = gen_load(object + HALF_WIDTH, 1);
    set_word(m68k.d[2], 2u * m68k.d[1] - 2u);
    set_word(m68k.d[1], difference(2, sum(2, m68k.d[1], mine(X_POSITION, 2)), gen_load(object + X_POSITION, 2)));
    is_super = branches(64u, gen_load(IS_SUPER, 1) != 0u, 12u);
    otherwise = is_super ? 12u : 8u;
    left = branches(8u, (s16)m68k.d[1] < 2, otherwise);
    if (!left && !branches(4u, (s16)m68k.d[1] >= (s16)m68k.d[2], otherwise)) {
        gen_native_charge(10u);
        return 0u;
    }
    teeter(left, is_super);
    if (is_super) return 1u;
    if (!left) set_word(m68k.d[2], sum(2, m68k.d[2], 6u));
    lean(left ? (s16)m68k.d[1] >= -4 : (s16)m68k.d[1] < (s16)m68k.d[2]);
    return 1u;
}

static u32 teeters_on_floor(void)
{
    u32 is_super, turns, left = 0u;
    set_codes(CODES_BUT_X, 0u, 0u);
    call(0x12240u, FLOOR_BELOW);
    if (branches(8u, (s16)m68k.d[1] < NO_FLOOR, 12u)) return 0u;
    is_super = branches(12u, gen_load(IS_SUPER, 1) != 0u, 12u);
    if (branches(16u, mine(RIGHT_TILT, 1) != EDGE_TILT, 8u)) {
        if (branches(16u, mine(LEFT_TILT, 1) != EDGE_TILT, 8u)) return 0u;
        left = 1u;
    }
    turns = teeter(left, is_super);
    if (is_super) return 1u;
    set_word(m68k.d[3], left ? sum(2, mine(X_POSITION, 2), 6u) : difference(2, mine(X_POSITION, 2), 6u));
    gen_native_charge(16u);
    if (left) call(turns ? 0x122FAu : 0x122D0u, FLOOR_BELOW_POINT);
    else call(turns ? 0x1229Cu : 0x12272u, FLOOR_BELOW_POINT);
    lean((s16)m68k.d[1] < NO_FLOOR);
    return 1u;
}

static u32 is_busy(void)
{
    if (branches(12u, mine(MOVE_LOCK, 2), 12u)) return 1u;
    steer(0u);
    set_byte(m68k.d[0], test(1, sum(1, mine(ANGLE, 1), EIGHTH_TURN) & QUADRANT));
    if (branches(28u, m68k.d[0] & QUADRANT, 12u) || branches(12u, mine(GROUND_SPEED, 2), 12u)) return 1u;
    set_mine(STATUS, 1, mine(STATUS, 1) & ~IS_PUSHING);
    set_mine(ANIMATION, 1, WAITS);
    if (branches(52u, !(mine(STATUS, 1) & IS_ON_OBJECT), 12u)) return teeters_on_floor();
    return teeters_on_object();
}

static u32 has_looked(u32 animation, u32 farthest, u32 step)
{
    u32 delay = sum(1, mine(LOOK_DELAY, 1), is_tick() ? 1u : 0u), shift = gen_load(m68k.a[5], 2);
    set_mine(ANIMATION, 1, animation);
    set_mine(LOOK_DELAY, 1, delay);
    if (branches(48u, delay < FULL_LOOK_DELAY, 8u)) return 0u;
    set_mine(LOOK_DELAY, 1, FULL_LOOK_DELAY);
    if (!branches(28u, shift == farthest, 8u)) {
        gen_store(m68k.a[5], 2, step & WORD_SIGN ? difference(2, shift, (u32)share(2)) : sum(2, shift, (u32)share(2)));
        gen_native_charge(22u);
    }
    return 1u;
}

static u32 is_camera_held(void)
{
    if (!is_busy()) {
        if (!branches(16u, !(gen_load(BUTTONS, 1) & HOLDS_UP), 8u)) return has_looked(LOOKS_UP, CAMERA_TOP, 2u);
        if (!branches(16u, !(gen_load(BUTTONS, 1) & HOLDS_DOWN), 8u)) return has_looked(DUCKS, CAMERA_BOTTOM, 0u - 2u);
    }
    set_mine(LOOK_DELAY, 1, 0u);
    gen_native_charge(16u);
    return 0u;
}

static void slow_down(void)
{
    u32 speed = mine(GROUND_SPEED, 2), friction = m68k.d[5] & 0xFFFFu, left;
    set_word(m68k.d[0], speed);
    if (branches(12u, speed == 0u, 8u)) return;
    left = branches(0u, speed & WORD_SIGN, 8u);
    set_ground_speed(left ? speed + friction : speed - friction, 0u);
    if (!left) gen_native_charge(10u);
}

static u32 scaled(u32 part)
{
    u32 speed = mine(GROUND_SPEED, 2), changes = (speed ^ speed << 1) & 0xFFFFu;
    u32 product = (u32)((s16)part * (s16)speed);
    for (; changes; changes &= changes - 1u) gen_native_charge(2u);
    gen_native_charge(70u);
    set_codes(X, 1u, (product >> 7 & 1u) * X);
    return (u32)((s32)product >> 8);
}

static void aim(u32 site, u32 first)
{
    set_byte(m68k.d[0], test(1, mine(ANGLE, 1)));
    gen_native_charge(12u);
    call(site, COSINE_AND_SINE);
    m68k.d[first] = scaled(m68k.d[first]);
    m68k.d[1u - first] = scaled(m68k.d[1u - first]);
}

static void set_speed(u32 offset, u32 speed)
{
    set_mine(offset, 2, speed);
    set_codes(CODES_BUT_X, speed << 16, 0u);
    gen_native_charge(12u);
}

static void push_out(u32 offset, u32 more, u32 is_added)
{
    u32 speed = mine(offset, 2);
    s32 way = (s32)(s16)more * 256;
    go_at_once(offset == X_SPEED ? X_POSITION : Y_POSITION, is_added ? way : -way);
    set_mine(offset, 2, is_added ? sum(2, speed, more) : difference(2, speed, more));
    gen_native_charge(16u);
}

static void stop_at_wall(u32 left)
{
    push_out(X_SPEED, m68k.d[1], !left);
    set_mine(GROUND_SPEED, 2, 0u);
    set_codes(CODES_BUT_X, mine(STATUS, 1) & FACES_LEFT, 0u);
    if (branches(32u, (mine(STATUS, 1) & FACES_LEFT) != left, 8u)) return;
    set_codes(Z, mine(STATUS, 1) & IS_PUSHING, 0u);
    set_mine(STATUS, 1, mine(STATUS, 1) | IS_PUSHING);
    gen_native_charge(20u);
}

/* The original looks where the speeds lead in one frame: in this pass that is less far. */
static void look_ahead(u32 site)
{
    u32 x_speed = mine(X_SPEED, 2), y_speed = mine(Y_SPEED, 2);
    if (s3_shares) {
        set_mine(X_SPEED, 2, share_word(x_speed));
        set_mine(Y_SPEED, 2, share_word(y_speed));
    }
    call(site, ROOM_IN_FRONT);
    if (!s3_shares) return;
    set_mine(X_SPEED, 2, x_speed);
    set_mine(Y_SPEED, 2, y_speed);
}

static void stop_at_walls(void)
{
    u32 speed = mine(GROUND_SPEED, 2), angle, side;
    set_codes(Z, mine(CONTROL, 1) & IGNORES_WALLS, 0u);
    if (branches(16u, mine(CONTROL, 1) & IGNORES_WALLS, 12u)) return;
    set_byte(m68k.d[0], sum(1, mine(ANGLE, 1), QUARTER_TURN));
    if (branches(20u, m68k.d[0] & BYTE_SIGN, 8u)) return;
    set_byte(m68k.d[1], QUARTER_TURN);
    set_codes(CODES_BUT_X, speed << 16, 0u);
    if (branches(20u, speed == 0u, 8u)) return;
    if (!branches(0u, speed & WORD_SIGN, 8u)) {
        set_word(m68k.d[1], 0u - m68k.d[1]);
        gen_native_charge(4u);
    }
    set_byte(m68k.d[0], sum(1, mine(ANGLE, 1), m68k.d[1]));
    angle = m68k.d[0];
    gen_native_charge(24u);
    m68k.a[7] -= 2u;
    gen_store(m68k.a[7], 2, test(2, angle & 0xFFFFu));
    look_ahead(0x1241Eu);
    m68k.a[7] += 2u;
    set_word(m68k.d[0], angle);
    set_codes(CODES_BUT_X, m68k.d[1] << 16, 0u);
    if (branches(12u, !(m68k.d[1] & WORD_SIGN), 8u)) return;
    set_word(m68k.d[1], m68k.d[1] << 8);
    side = (angle + EIGHTH_TURN) & QUADRANT;
    set_byte(m68k.d[0], side);
    if (branches(38u, side == 0u, 8u)) push_out(Y_SPEED, m68k.d[1], 1u);
    else if (branches(8u, side == WALL_ON_LEFT, 8u)) stop_at_wall(1u);
    else if (branches(8u, side == WALL_ABOVE, 8u)) push_out(Y_SPEED, m68k.d[1], 0u);
    else stop_at_wall(0u);
}

static void walk(void)
{
    set_word(m68k.d[6], gen_load(m68k.a[4], 2));
    set_word(m68k.d[5], share_word(gen_load(m68k.a[4] + 2u, 2)));
    set_word(m68k.d[4], share_word(gen_load(m68k.a[4] + 4u, 2)));
    if (!branches(44u, mine(POWERS, 1) & BYTE_SIGN, 12u)) {
        if (!is_camera_held()) recenter_camera();
        if (!branches(12u, !gen_load(IS_SUPER, 1), 12u)) {
            set_word(m68k.d[5], share_word(SUPER_FRICTION));
            gen_native_charge(8u);
        }
        set_byte(m68k.d[0], gen_load(BUTTONS, 1) & (HOLDS_LEFT | HOLDS_RIGHT));
        if (!branches(20u, m68k.d[0] & 0xFFu, 8u)) slow_down();
    }
    aim(0x123DAu, 1u);
    set_speed(X_SPEED, m68k.d[1]);
    set_speed(Y_SPEED, m68k.d[0]);
}

static void stop_roll(void)
{
    u32 height = mine(Y_RADIUS, 1), left = mine(STATUS, 1) & FACES_LEFT;
    if (branches(12u, mine(SPIN_DASH, 1), 8u)) {
        set_mine(GROUND_SPEED, 2, left ? 0u - FORCED_ROLL : FORCED_ROLL);
        if (left) carry(1u);
        gen_native_charge(left ? 56u : 42u);
        return;
    }
    set_mine(STATUS, 1, mine(STATUS, 1) & ~IS_ROLLING);
    set_mine(Y_RADIUS, 1, mine(NORMAL_Y_RADIUS, 1));
    set_mine(X_RADIUS, 1, mine(NORMAL_X_RADIUS, 1));
    set_mine(ANIMATION, 1, WAITS);
    set_word(m68k.d[0], (u32)(s32)(s8)(height - mine(NORMAL_Y_RADIUS, 1)));
    set_mine(Y_POSITION, 2, sum(2, mine(Y_POSITION, 2), m68k.d[0]));
    gen_native_charge(130u);
}

static void roll(void)
{
    u32 is_fast, is_fast_left;
    set_word(m68k.d[6], gen_load(m68k.a[4], 2) << 1);
    set_word(m68k.d[5], share_word((u32)((s16)gen_load(m68k.a[4] + 2u, 2) >> 1)));
    carry(gen_load(m68k.a[4] + 2u, 2) & 1u);
    set_word(m68k.d[4], share_word(ROLL_BRAKE));
    if (!branches(56u, mine(SPIN_DASH, 1) & BYTE_SIGN, 12u)
        && !branches(12u, mine(POWERS, 1) & BYTE_SIGN, 12u)) {
        if (!branches(12u, mine(MOVE_LOCK, 2), 8u)) steer(1u);
        slow_down();
        if (!branches(12u, mine(GROUND_SPEED, 2), 8u) && is_tick() && !is_pulled_on(gen_load(m68k.a[4] + 2u, 2) >> 1)) stop_roll();
    }
    recenter_camera();
    aim(0x12646u, 0u);
    set_speed(Y_SPEED, m68k.d[0]);
    is_fast = (s16)m68k.d[1] > FASTEST_ROLL;
    is_fast_left = (s16)m68k.d[1] < -FASTEST_ROLL;
    if (is_fast || is_fast_left) set_word(m68k.d[1], is_fast ? FASTEST_ROLL : 0u - FASTEST_ROLL);
    set_speed(X_SPEED, m68k.d[1]);
    gen_native_charge(46u + 6u * (is_fast + is_fast_left));
}

void Sonic_MoveAndRoll(void)
{
    if (m68k.pc == ENTRY_ROLL) roll();
    else walk();
    stop_at_walls();
    gen_native_charge(16u);
}
