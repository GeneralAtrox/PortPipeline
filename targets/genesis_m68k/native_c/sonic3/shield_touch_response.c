/* A shield turns shots away. */
#include "s3_piece.h"

#define COSINE_AND_SINE 0x00001FD4u
#define ANGLE_OF 0x0000226Cu
#define TOUCH_SIZES 0x0001123Cu
#define TOUCHABLE_OBJECTS 0xFFFFE380u

enum { X_POSITION = 0x10, Y_POSITION = 0x14, X_SPEED = 0x18, Y_SPEED = 0x1A, TOUCH_FLAGS = 0x28, SHIELD = 0x2B };
enum { ELEMENTAL_SHIELDS = 0x71, HURTS = 0x80, TOUCH_KIND = 0xC0, TOUCH_SIZE = 0x3F, CAN_BE_DEFLECTED = 8 };
enum { SHIELD_RADIUS = 0x18, SHIELD_SIZE = 0x30, DEFLECTED_SPEED = 0x800 };

static void put_word(u32 *reg, u32 value)
{
    *reg = (*reg & 0xFFFF0000u) | (value & 0xFFFFu);
}

static void put_byte(u32 *reg, u32 value)
{
    *reg = (*reg & 0xFFFFFF00u) | (value & 0xFFu);
}

static u32 takes(u32 taken, u32 length)
{
    gen_native_charge(taken ? 10u : length);
    return taken;
}

static u32 field(u32 object, u32 offset)
{
    return gen_load(object + offset, 2);
}

static u32 is_in_reach(u32 position_field, u32 shield_edge, u32 length)
{
    u32 radius = gen_load(m68k.a[2], 1);
    u32 edge = (field(m68k.a[1], position_field) - radius) & 0xFFFFu;
    u32 distance = (edge - shield_edge) & 0xFFFFu;
    m68k.a[2] += 1u;
    m68k.d[1] = radius;
    put_word(&m68k.d[0], distance);
    gen_native_charge(32u);
    if (takes(edge >= shield_edge, 8u)) {
        gen_native_charge(4u);
        return !takes(distance > SHIELD_SIZE, 8u);
    }
    m68k.d[1] = 2u * radius;
    put_word(&m68k.d[0], distance + 2u * radius);
    gen_native_charge(8u);
    if (takes(distance + 2u * radius > 0xFFFFu, length)) return 1u;
    gen_native_charge(10u);
    return 0u;
}

static u32 is_touched(void)
{
    u32 flags = gen_load(m68k.a[1] + TOUCH_FLAGS, 1);
    put_byte(&m68k.d[0], flags & TOUCH_KIND);
    gen_native_charge(36u);
    if (!takes((flags & TOUCH_KIND) == HURTS, 8u)) return 0u;
    put_word(&m68k.d[0], flags & TOUCH_SIZE);
    gen_native_charge(20u);
    if (takes(!(flags & TOUCH_SIZE), 8u)) return 0u;
    put_word(&m68k.d[0], 2u * (flags & TOUCH_SIZE));
    m68k.a[2] = TOUCH_SIZES + 2u * (flags & TOUCH_SIZE);
    gen_native_charge(28u);
    return is_in_reach(X_POSITION, m68k.d[2] & 0xFFFFu, 8u) && is_in_reach(Y_POSITION, m68k.d[3] & 0xFFFFu, 12u);
}

static u32 can_be_deflected(void)
{
    u32 bit = gen_load(m68k.a[1] + SHIELD, 1) & CAN_BE_DEFLECTED;
    put_byte(&m68k.d[0], bit);
    gen_native_charge(20u);
    return !takes(!bit, 8u);
}

static u32 deflected_speed(u32 direction)
{
    return 0u - (u32)(s32)(s16)direction * (DEFLECTED_SPEED >> 8);
}

static void deflect(void)
{
    m68k.d[1] = (field(m68k.a[0], X_POSITION) - field(m68k.a[1], X_POSITION)) & 0xFFFFu;
    put_word(&m68k.d[2], difference(2, field(m68k.a[0], Y_POSITION), field(m68k.a[1], Y_POSITION)));
    gen_native_charge(48u);
    call(0x116B6u, ANGLE_OF);
    call(0x116BCu, COSINE_AND_SINE);
    gen_native_charge(192u);
    m68k.sr &= ~X;
    m68k.d[1] = deflected_speed(m68k.d[1]);
    m68k.d[0] = deflected_speed(m68k.d[0]);
    gen_store(m68k.a[1] + X_SPEED, 2, m68k.d[1]);
    gen_store(m68k.a[1] + Y_SPEED, 2, m68k.d[0]);
    gen_store(m68k.a[1] + TOUCH_FLAGS, 1, 0u);
}

static u32 next_list_word(void)
{
    u32 value = gen_load(m68k.a[4], 2);
    m68k.a[4] += 2u;
    return value;
}

static void touch_objects(void)
{
    u32 left = next_list_word();
    put_word(&m68k.d[6], left);
    if (takes(!left, 8u)) {
        gen_native_charge(16u);
        return;
    }
    m68k.sr &= ~X;
    do {
        m68k.a[1] = (u32)(s32)(s16)next_list_word();
        if (is_touched() && can_be_deflected()) {
            deflect();
            return;
        }
        left -= 2u;
        put_word(&m68k.d[6], left);
        gen_native_charge(4u);
    } while (takes(left, 8u));
    gen_native_charge(16u);
}

void Shield_TouchResponse(void)
{
    u32 shield = gen_load(m68k.a[0] + SHIELD, 1) & ELEMENTAL_SHIELDS;
    u32 top;
    put_byte(&m68k.d[0], shield);
    gen_native_charge(20u);
    if (takes(!shield, 8u)) {
        gen_native_charge(16u);
    } else {
        top = field(m68k.a[0], Y_POSITION);
        put_word(&m68k.d[2], field(m68k.a[0], X_POSITION) - SHIELD_RADIUS);
        put_word(&m68k.d[3], top - SHIELD_RADIUS);
        put_word(&m68k.d[4], SHIELD_SIZE);
        put_word(&m68k.d[5], SHIELD_SIZE);
        m68k.a[4] = TOUCHABLE_OBJECTS;
        m68k.sr = (u16)((m68k.sr & ~X) | (top < SHIELD_RADIUS ? X : 0u));
        gen_native_charge(72u);
        touch_objects();
    }
    m68k.sr = (u16)((m68k.sr & ~CODES_BUT_X) | Z);
}
