/* A player touches enemies, rings, monitors, bosses and what hurts. The console looks once in a frame, and so does
 * a level at a higher rate */
#include "s3_piece.h"

#define PLAYER_1 0xFFFFB000u
#define TOUCHABLE_OBJECTS 0xFFFFE380u
#define CHAIN_COUNT 0xFFFFF7D0u
#define RINGS 0xFFFFFE20u
#define RINGS_OF_PLAYER_2 0xFFFFFED0u
#define IS_VERSUS 0xFFFFFFD8u
#define its(offset, size) gen_load(m68k.a[1] + (offset), size)
#define set_its(offset, size, value) gen_store(m68k.a[1] + (offset), size, value)

enum { PLAY_SOUND = 0x00160A, COSINE_AND_SINE = 0x001FD4, ANGLE_OF = 0x00226C, ADD_SCORE = 0x00EA46 };
enum { COLLECT_RINGS = 0x00F6C6, TOUCH_WITH_SHIELD = 0x011610, RESET_ON_FLOOR = 0x013038, ALLOCATE_OBJECT = 0x01A0C2 };
enum { TOUCH_SIZES = 0x01123C, SCORES = 0x011434, KILL_PLAYER = 0x011562, SCATTERED_RINGS = 0x018E26, EXPLOSION = 0x01C214 };
enum { ROUTINE = 5, X_POSITION = 0x10, Y_POSITION = 0x14, X_SPEED = 0x18, Y_SPEED = 0x1A, GROUND_SPEED = 0x1C };
enum { Y_RADIUS = 0x1E, ANIMATION = 0x20, SAVED_TOUCH = 0x25, TOUCH = 0x28, HITS_LEFT = 0x29, STATUS = 0x2A };
enum { SHIELD = 0x2B, DOUBLE_JUMP = 0x2F, SAFE_FRAMES = 0x34, HYPER_FLAGS = 0x37, CHARACTER = 0x38, STANDER_BIT = 0x3B };
enum { STANDER_FLAGS = 0x3C, IS_FALLING = 0x3C, OWNER = 0x3E, POINTS = 0x3E, BREAKER = 0x42 };
enum { ENEMY = 0, SPECIAL = 0xC0, HURTFUL = 0x80, TOUCH_KIND = 0xC0, TOUCH_SIZE = 0x3F, MONITOR = 6, HAS_SHIELD = 1 };
enum { IS_INVINCIBLE = 2, PROTECTIONS = 0x73, LOST_WITH_SHIELD = 0x71, CAN_BE_DEFLECTED = 8, IN_AIR = 2, IS_STOOD_ON = 4 };
enum { UNDER_WATER = 0x40, IS_DESTROYED = 0x80, ROLLS = 2, SPIN_DASHES = 9, IS_HURT = 0x1A, TAILS = 1, DEFLECTED_SPEED = 8 };
enum { HURT_SOUND = 0x35, HURT_FRAMES = 0x78, NOT_YET_SAFE = 0x5A, NEXT_ROUTINE = 4, BOUNCE = 0x100, SWING_RADIUS = 0x18 };
enum { SWING_SIZE = 0x30, BODY_RADIUS = 8, BODY_WIDTH = 0x10, NESTED_FRAME = 6, SIGN = 0x80 };

static void put_codes(u32 changed, u32 codes)
{
    m68k.sr = (u16)((m68k.sr & ~changed) | (codes & changed));
}

static u32 codes_of(u32 value, u32 sign)
{
    return (value & sign ? N : 0u) | (value & (2u * sign - 1u) ? 0u : Z);
}

static u32 codes_of_difference(u32 value, u32 less, u32 sign)
{
    u32 left = value - less;
    return codes_of(left, sign) | ((value ^ less) & (value ^ left) & sign ? V : 0u) | (value < less ? X | C : 0u);
}

static void negate_mine(u32 offset)
{
    set_mine(offset, 2, difference(2, 0u, mine(offset, 2)));
}

static void find_angle_to_object(u32 site)
{
    set_word(m68k.d[1], difference(2, mine(X_POSITION, 2), its(X_POSITION, 2)));
    set_word(m68k.d[2], difference(2, mine(Y_POSITION, 2), its(Y_POSITION, 2)));
    gen_native_charge(48u);
    call(site, ANGLE_OF);
}

static u32 deflect(void)
{
    find_angle_to_object(0x11488u);
    call(0x1148Eu, COSINE_AND_SINE);
    m68k.d[1] = 0u - (u32)(s32)(s16)m68k.d[1] * DEFLECTED_SPEED;
    m68k.d[0] = 0u - (u32)(s32)(s16)m68k.d[0] * DEFLECTED_SPEED;
    set_its(X_SPEED, 2, m68k.d[1]);
    set_its(Y_SPEED, 2, m68k.d[0]);
    set_its(TOUCH, 1, 0u);
    put_codes(X, 0u);
    gen_native_charge(186u);
    return 1u;
}

static u32 can_deflect(u32 protections)
{
    if (protections && !branches(16u, mine(SHIELD, 1) & HAS_SHIELD, 8u)) return 0u;
    if (!protections && branches(16u, mine(DOUBLE_JUMP, 1) != 1u, 8u)) return 0u;
    set_byte(m68k.d[0], its(SHIELD, 1) & CAN_BE_DEFLECTED);
    return !branches(20u, !(m68k.d[0] & 0xFFu), 8u);
}

static u32 is_unharmed(void)
{
    u32 protections = mine(SHIELD, 1) & PROTECTIONS;
    set_byte(m68k.d[0], protections & its(SHIELD, 1));
    if (!branches(20u, !protections, 8u) && branches(12u, m68k.d[0] & 0xFFu, 8u)) return 1u;
    if (can_deflect(protections)) return deflect();
    return !branches(16u, !(mine(SHIELD, 1) & IS_INVINCIBLE), 8u) || branches(16u, mine(SAFE_FRAMES, 1), 8u);
}

static void scatter_rings(void)
{
    put_codes(CODES_BUT_X, codes_of(m68k.d[0], WORD_SIGN));
    call(0x114E0u, ALLOCATE_OBJECT);
    if (branches(0u, !(m68k.sr & Z), 80u)) return;
    set_its(0u, 4, SCATTERED_RINGS);
    set_its(X_POSITION, 2, mine(X_POSITION, 2));
    set_its(Y_POSITION, 2, mine(Y_POSITION, 2));
    set_its(OWNER, 2, m68k.a[0]);
}

static u32 is_killed(void)
{
    m68k.a[2] = m68k.a[1];
    set_word(m68k.d[0], gen_load(RINGS, 2));
    if (!branches(26u, m68k.a[0] == PLAYER_1, 8u)) {
        if (branches(12u, !gen_load(IS_VERSUS, 2), 20u)) return 0u;
        set_word(m68k.d[0], gen_load(RINGS_OF_PLAYER_2, 2));
    }
    if (!branches(16u, mine(SHIELD, 1) & HAS_SHIELD, 8u)) {
        if (branches(12u, mine(HYPER_FLAGS, 1) & SIGN, 8u)) return 0u;
        if (branches(4u, !(m68k.d[0] & 0xFFFFu), 12u)) return 1u;
        scatter_rings();
    }
    set_mine(SHIELD, 1, mine(SHIELD, 1) & ~LOST_WITH_SHIELD);
    gen_native_charge(20u);
    return 0u;
}

static void knock_back(void)
{
    set_mine(ROUTINE, 1, test(1, NEXT_ROUTINE));
    gen_native_charge(16u);
    call(0x1150Au, RESET_ON_FLOOR);
    set_mine(STATUS, 1, mine(STATUS, 1) | IN_AIR);
    u32 is_slow = !branches(68u, !(mine(STATUS, 1) & UNDER_WATER), 40u);
    set_mine(Y_SPEED, 2, is_slow ? 0xFE00u : 0xFC00u);
    set_mine(X_SPEED, 2, is_slow ? 0xFF00u : 0xFE00u);
    if (!branches(24u, mine(X_POSITION, 2) < gen_load(m68k.a[2] + X_POSITION, 2), 24u)) negate_mine(X_SPEED);
    set_mine(GROUND_SPEED, 2, 0u);
    set_mine(ANIMATION, 1, IS_HURT);
    set_mine(SAFE_FRAMES, 1, HURT_FRAMES);
    m68k.d[0] = test(4, HURT_SOUND);
    gen_native_charge(52u);
    call(0x11558u, PLAY_SOUND);
}

static void touch_hurtful(void)
{
    u32 is_hurt = !is_unharmed();
    if (is_hurt && is_killed()) {
        put_codes(CODES_BUT_X, Z);
        m68k.pc = KILL_PLAYER;
        return;
    }
    if (is_hurt) knock_back();
    m68k.d[0] = 0xFFFFFFFFu;
    put_codes(CODES_BUT_X, N);
    gen_native_charge(20u);
}

static u32 is_beaten(void)
{
    if (branches(16u, mine(SHIELD, 1) & IS_INVINCIBLE, 8u) || branches(16u, mine(ANIMATION, 1) == SPIN_DASHES, 8u)
        || branches(16u, mine(ANIMATION, 1) == ROLLS, 8u)) return 1u;
    if (branches(16u, mine(CHARACTER, 1) != TAILS, 12u) || branches(12u, !mine(DOUBLE_JUMP, 1), 12u)
        || branches(16u, mine(STATUS, 1) & UNDER_WATER, 12u)) return 0u;
    find_angle_to_object(0x1137Au);
    u32 angle = m68k.d[0] & 0xFFu;
    set_byte(m68k.d[0], angle - 0x20u);
    put_codes(X, codes_of_difference(angle, 0x20u, SIGN));
    return !branches(16u, ((angle - 0x20u) & 0xFFu) >= 0x40u, 12u);
}

static void bounce_off_boss(void)
{
    negate_mine(X_SPEED);
    negate_mine(Y_SPEED);
    negate_mine(GROUND_SPEED);
    set_its(SAVED_TOUCH, 1, its(TOUCH, 1));
    set_its(TOUCH, 1, 0u);
    set_its(HITS_LEFT, 1, difference(1, its(HITS_LEFT, 1), 1u));
    if (branches(100u, its(HITS_LEFT, 1), 28u)) return;
    put_codes(Z, its(STATUS, 1) & IS_DESTROYED ? 0u : Z);
    set_its(STATUS, 1, its(STATUS, 1) | IS_DESTROYED);
}

static void score_for_enemy(void)
{
    u32 chain = gen_load(CHAIN_COUNT, 2);
    gen_store(CHAIN_COUNT, 2, sum(2, chain, 2u));
    m68k.d[0] = chain < 6u ? chain : 6u;
    set_its(POINTS, 2, m68k.d[0]);
    set_word(m68k.d[0], gen_load(SCORES + m68k.d[0], 2));
    compare(2, gen_load(CHAIN_COUNT, 2), 0x20u);
    if (!branches(chain < 6u ? 76u : 78u, gen_load(CHAIN_COUNT, 2) < 0x20u, 32u)) {
        set_word(m68k.d[0], 1000u);
        set_its(POINTS, 2, test(2, 10u));
    }
    m68k.a[3] = m68k.a[0];
    gen_native_charge(4u);
    call(0x113FEu, ADD_SCORE);
}

static void bounce_off_enemy(void)
{
    u32 speed = mine(Y_SPEED, 2);
    u32 is_rising = branches(64u, speed & WORD_SIGN, 8u);
    if (!is_rising) set_word(m68k.d[0], mine(Y_POSITION, 2));
    if (!is_rising && !branches(24u, mine(Y_POSITION, 2) >= its(Y_POSITION, 2), 8u)) {
        negate_mine(Y_SPEED);
        return;
    }
    set_mine(Y_SPEED, 2, is_rising ? sum(2, speed, BOUNCE) : difference(2, speed, BOUNCE));
    gen_native_charge(4u);
}

static void destroy_enemy(void)
{
    if (!branches(16u, !(its(STATUS, 1) & IS_STOOD_ON), 44u)) {
        set_byte(m68k.d[0], its(STANDER_BIT, 1));
        m68k.a[2] = (u32)(s32)(s16)its(STANDER_FLAGS, 2);
        gen_store(m68k.a[2], 1, gen_load(m68k.a[2], 1) & ~(1u << (m68k.d[0] & 7u)));
    }
    set_its(STATUS, 1, its(STATUS, 1) | IS_DESTROYED);
    gen_native_charge(20u);
    score_for_enemy();
    gen_native_charge(16u);
    set_its(0u, 4, EXPLOSION);
    set_its(ROUTINE, 1, 0u);
    bounce_off_enemy();
}

static void touch_enemy(void)
{
    if (!is_beaten()) touch_hurtful();
    else if (branches(28u, !its(HITS_LEFT, 1), 8u)) destroy_enemy();
    else bounce_off_boss();
}

static void bump_monitor_from_below(void)
{
    u32 top = (mine(Y_POSITION, 2) - 0x10u) & 0xFFFFu;
    set_word(m68k.d[0], top);
    put_codes(CODES, codes_of_difference(top, its(Y_POSITION, 2), WORD_SIGN));
    put_codes(X, codes_of_difference(mine(Y_POSITION, 2), 0x10u, WORD_SIGN));
    if (branches(32u, top < its(Y_POSITION, 2), 52u)) return;
    negate_mine(Y_SPEED);
    set_its(Y_SPEED, 2, 0xFE80u);
    put_codes(CODES_BUT_X, codes_of(its(IS_FALLING, 1), SIGN));
    if (branches(0u, its(IS_FALLING, 1), 24u)) return;
    set_its(IS_FALLING, 1, 4u);
    put_codes(CODES_BUT_X, 0u);
}

static void break_monitor(void)
{
    put_codes(CODES_BUT_X, Z);
    if (!branches(10u, m68k.a[0] == PLAYER_1, 8u) && branches(12u, !gen_load(IS_VERSUS, 2), 8u)) return;
    put_codes(CODES_BUT_X, codes_of_difference(mine(ANIMATION, 1), ROLLS, SIGN));
    if (branches(16u, mine(ANIMATION, 1) != ROLLS, 52u)) return;
    negate_mine(Y_SPEED);
    set_its(ROUTINE, 1, NEXT_ROUTINE);
    set_its(BREAKER, 2, m68k.a[0]);
    put_codes(CODES_BUT_X, codes_of(m68k.a[0], WORD_SIGN));
}

static void touch_ring(void)
{
    u32 is_versus = gen_load(IS_VERSUS, 2);
    u32 safe_frames = gen_load((is_versus ? m68k.a[0] : PLAYER_1) + SAFE_FRAMES, 1);
    set_byte(m68k.d[0], safe_frames);
    put_codes(CODES_BUT_X, codes_of_difference(safe_frames, NOT_YET_SAFE, SIGN));
    if (branches(is_versus ? 68u : 58u, safe_frames >= NOT_YET_SAFE, 28u)) return;
    set_its(ROUTINE, 1, NEXT_ROUTINE);
    put_codes(CODES_BUT_X, 0u);
}

static void touch_item(void)
{
    set_byte(m68k.d[0], its(TOUCH, 1) & TOUCH_SIZE);
    if (!branches(28u, (m68k.d[0] & 0xFFu) == MONITOR, 8u)) touch_ring();
    else if (branches(28u, !(mine(Y_SPEED, 2) & WORD_SIGN), 8u)) break_monitor();
    else bump_monitor_from_below();
}

static u32 is_size(u32 size)
{
    return branches(8u, (m68k.d[1] & 0xFFu) == size, 8u);
}

static void touch_special(void)
{
    u32 count = its(HITS_LEFT, 1);
    set_byte(m68k.d[1], its(TOUCH, 1) & TOUCH_SIZE);
    put_codes(CODES_BUT_X, codes_of_difference(m68k.d[1] & 0xFFu, 0x21u, SIGN));
    gen_native_charge(36u);
    if (is_size(7u) || is_size(6u) || is_size(0xAu) || is_size(0xCu) || is_size(0x15u) || is_size(0x16u) || is_size(0x17u)
        || is_size(0x18u) || is_size(0x21u)) {
        set_word(m68k.d[1], m68k.a[0] - PLAYER_1);
        if (!branches(28u, m68k.a[0] == PLAYER_1, 24u)) count = (count + 1u) & 0xFFu;
        set_its(HITS_LEFT, 1, sum(1, count, 1u));
    }
}

static void touch_object(void)
{
    u32 kind = its(TOUCH, 1) & TOUCH_KIND;
    set_byte(m68k.d[1], kind);
    if (branches(20u, kind == ENEMY, 12u)) touch_enemy();
    else if (branches(8u, kind == SPECIAL, 12u)) touch_special();
    else if (branches(4u, kind == HURTFUL, 12u)) touch_hurtful();
    else touch_item();
}

static u32 is_in_reach(u32 position, u32 player_edge, u32 player_size, u32 clocks_if_missed)
{
    u32 radius = gen_load(m68k.a[2], 1);
    u32 edge = (its(position, 2) - radius) & 0xFFFFu;
    u32 distance = (edge - player_edge) & 0xFFFFu;
    u32 is_right = edge >= player_edge;
    m68k.a[2] += 1u;
    m68k.d[1] = is_right ? radius : 2u * radius;
    set_word(m68k.d[0], is_right ? distance : distance + 2u * radius);
    put_codes(X, !is_right && distance + 2u * radius > 0xFFFFu ? X : 0u);
    if (branches(32u, is_right, 8u)) return !branches(4u, distance > player_size, 8u);
    return branches(8u, distance + 2u * radius > 0xFFFFu, clocks_if_missed);
}

static u32 touches_object(void)
{
    u32 flags = its(TOUCH, 1);
    set_byte(m68k.d[0], flags);
    if (!branches(20u, flags, 8u)) return 0u;
    set_word(m68k.d[0], 2u * (flags & TOUCH_SIZE));
    m68k.a[2] = TOUCH_SIZES + 2u * (flags & TOUCH_SIZE);
    gen_native_charge(24u);
    if (!is_in_reach(X_POSITION, m68k.d[2] & 0xFFFFu, m68k.d[4] & 0xFFFFu, 18u)
        || !is_in_reach(Y_POSITION, m68k.d[3] & 0xFFFFu, m68k.d[5] & 0xFFFFu, 22u)) return 0u;
    if (!(m68k.sr & X)) gen_native_charge(10u);
    touch_object();
    return 1u;
}

static void touch_objects(void)
{
    u32 left = gen_load(TOUCHABLE_OBJECTS, 2);
    m68k.a[4] = TOUCHABLE_OBJECTS + 2u;
    set_word(m68k.d[6], left);
    if (!branches(left ? 16u : 32u, !left, 8u)) {
        do {
            m68k.a[1] = (u32)(s32)(s16)gen_load(m68k.a[4], 2);
            m68k.a[4] += 2u;
            if (touches_object()) return;
            left -= 2u;
            set_word(m68k.d[6], left);
        } while (branches(4u, left, 28u));
        m68k.d[0] = 0u;
        put_codes(X, 0u);
    }
    put_codes(CODES_BUT_X, Z);
}

static void swing_shield(void)
{
    u32 top = mine(Y_POSITION, 2), shield = mine(SHIELD, 1);
    set_mine(SHIELD, 1, mine(SHIELD, 1) | IS_INVINCIBLE);
    set_word(m68k.d[2], mine(X_POSITION, 2) - SWING_RADIUS);
    set_word(m68k.d[3], top - SWING_RADIUS);
    put_codes(X, codes_of_difference(top, SWING_RADIUS, WORD_SIGN));
    set_word(m68k.d[4], SWING_SIZE);
    set_word(m68k.d[5], SWING_SIZE);
    m68k.a[7] -= 2u;
    gen_store(m68k.a[7], 2, (m68k.d[0] & 0xFF00u) | shield);
    enter(0x111B2u);
    gen_native_charge(114u);
    touch_objects();
    m68k.a[7] += NESTED_FRAME;
    set_mine(SHIELD, 1, mine(SHIELD, 1) & ~IS_INVINCIBLE);
    m68k.d[0] = 0u;
    put_codes(CODES_BUT_X, Z);
    gen_native_charge(66u);
}

static void touch_with_body(void)
{
    u32 radius = (mine(Y_RADIUS, 1) - 3u) & 0xFFu;
    set_word(m68k.d[2], mine(X_POSITION, 2) - BODY_RADIUS);
    set_word(m68k.d[3], mine(Y_POSITION, 2) - radius);
    set_word(m68k.d[4], BODY_WIDTH);
    m68k.d[5] = 2u * radius;
    put_codes(X, 0u);
    gen_native_charge(68u);
    touch_objects();
}

void TouchResponse(void)
{
    gen_native_charge(4u);
    call(0x1116Au, COLLECT_RINGS);
    call(0x11170u, TOUCH_WITH_SHIELD);
    u32 is_sonic = !branches(12u, mine(CHARACTER, 1), 8u);
    if (is_sonic) set_byte(m68k.d[0], mine(SHIELD, 1) & PROTECTIONS);
    if (is_sonic && !branches(20u, m68k.d[0] & 0xFFu, 8u) && !branches(16u, mine(DOUBLE_JUMP, 1) != 1u, 8u)) swing_shield();
    else touch_with_body();
}
