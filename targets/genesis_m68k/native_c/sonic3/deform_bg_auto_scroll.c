/* Backgrounds that move by themselves, and the shaking ground */
#include "s3_piece.h"

#define SCROLL_LINES 0xFFFFA800u
#define LAYER_POSITIONS_END 0xFFFFA814u
#define LAYER_POSITIONS_MIDDLE 0xFFFFA816u
#define PARALLAX_LAYERS_END 0xFFFFA81Cu
#define FIRST_LAYER 0xFFFFA804u
#define CLOUD_LINES 0xFFFFA808u
#define NEAR_LAYERS 0xFFFFA830u
#define SKYLINE 0xFFFFA836u
#define CLOUD_DRIFT 0xFFFFA838u
#define FAR_DRIFT 0xFFFFA83Cu
#define PLAYER_ROUTINE 0xFFFFB005u
#define CAMERA_X 0xFFFFEE80u
#define CAMERA_Y 0xFFFFEE84u
#define BACKGROUND_X 0xFFFFEE8Cu
#define BACKGROUND_Y 0xFFFFEE90u
#define EVENT_STAGE 0xFFFFEEC0u
#define SHAKE_TIMER 0xFFFFEECCu
#define SHAKE 0xFFFFEECEu
#define LAST_SHAKE 0xFFFFEED0u
#define BACKGROUND_STAGE 0xFFFFEED2u
#define RISE 0xFFFFEED4u
#define EVENT_CAMERA_X 0xFFFFEEDEu
#define CLOUDS_ARE_HELD 0xFFFFEEE0u
#define LEVEL_FRAMES 0xFFFFFE04u
#define TIMED_SHAKES 0x0003A11Cu
#define CONSTANT_SHAKES 0x0003A130u
#define CLOUD_OFFSETS 0x0003D4C8u
#define LINE_OFFSETS 0x0003D4E6u

enum { ENTRY_MOUNTAINS = 0x03B03E, ENTRY_RISE = 0x03B152, ENTRY_PARALLAX = 0x03C970, ENTRY_CLOUDS = 0x03D1D0 };
enum { LOOP_ENDED = 0xFFFF };
enum { IS_DEAD = 6, SHAKE_PERIOD = 0x40, HIGHEST_RISE = 0xA000, RISE_PER_FRAME = 0x280, FOLLOWS_EVENT = 8, LAST_STAGE = 12 };
enum { FAR_LAYERS = 6, MIDDLE_LAYERS = 13, PARALLAX_LAYERS = 9, DRIFTING_LAYERS = 5 };
enum { SKY_LAYERS = 8, CLOUDS = 15, CLOUD_LINE_COUNT = 23 };

static void put_word(u32 *reg, u32 value)
{
    *reg = (*reg & 0xFFFF0000u) | (value & 0xFFFFu);
}

static u32 takes(u32 taken)
{
    gen_native_charge(taken ? 10u : 8u);
    return taken;
}

static u32 shifted_right(u32 value, u32 count)
{
    return (u32)((s32)value >> count);
}

static void put_codes(u32 codes)
{
    m68k.sr = (u16)((m68k.sr & ~CODES_BUT_X) | codes);
}

static u32 codes_of_word(u32 value)
{
    return (value & WORD_SIGN ? N : 0u) | (value & 0xFFFFu ? 0u : Z);
}

static u32 codes_of_long(u32 value)
{
    return (value >> 31 ? N : 0u) | (value ? 0u : Z);
}

static void set_carry(u32 is_set)
{
    m68k.sr = (u16)((m68k.sr & ~X) | (is_set ? X : 0u));
}

static u32 is_player_dead(void)
{
    u32 routine = gen_load(PLAYER_ROUTINE, 1);
    u32 left = (routine - IS_DEAD) & 0xFFu;
    put_codes((left & 0x80u ? N : 0u) | (left ? 0u : Z) | (routine & ~left & 0x80u ? V : 0u) | (routine < IS_DEAD ? C : 0u));
    gen_native_charge(16u);
    return takes(routine >= IS_DEAD);
}

static void store_shake(u32 shake)
{
    put_word(&m68k.d[0], shake);
    gen_store(SHAKE, 2, shake);
    put_codes(codes_of_word(shake));
    gen_native_charge(62u);
}

static void stop_shake(void)
{
    gen_store(SHAKE, 2, 0u);
    put_codes(Z);
    gen_native_charge(32u);
}

static void update_shake(void)
{
    u32 timer;
    gen_store(LAST_SHAKE, 2, gen_load(SHAKE, 2));
    if (!is_tick()) return;
    gen_native_charge(20u);
    if (is_player_dead()) {
        stop_shake();
        return;
    }
    timer = gen_load(SHAKE_TIMER, 2);
    put_word(&m68k.d[0], timer);
    gen_native_charge(12u);
    if (takes(!timer)) {
        stop_shake();
    } else if (takes(timer & WORD_SIGN)) {
        store_shake(gen_load(CONSTANT_SHAKES + gen_load(LEVEL_FRAMES, 2) % SHAKE_PERIOD, 1));
    } else {
        gen_store(SHAKE_TIMER, 2, timer - 1u);
        set_carry(0u);
        store_shake((u32)(s32)(s8)gen_load(TIMED_SHAKES + timer - 1u, 1));
    }
}

static void place_near_layers(u32 position, u32 step)
{
    gen_store(NEAR_LAYERS, 2, position >> 16);
    position += step;
    gen_store(FIRST_LAYER, 2, position >> 16);
    gen_store(NEAR_LAYERS + 2u, 2, position >> 16);
    gen_store(NEAR_LAYERS + 10u, 2, position >> 16);
    position += step;
    gen_store(NEAR_LAYERS + 4u, 2, position >> 16);
    gen_store(NEAR_LAYERS + 8u, 2, position >> 16);
    position += step;
    gen_store(NEAR_LAYERS + 6u, 2, position >> 16);
}

static void place_far_layers(u32 position, u32 step)
{
    u32 left;
    u32 line = LAYER_POSITIONS_END;
    u32 drift = gen_load(FAR_DRIFT, 4);
    gen_store(FAR_DRIFT, 4, drift + 0x2000u);
    drift = s3_drift(drift, 0x2000u);
    m68k.d[3] = drift;
    for (left = FAR_LAYERS; left; left -= 1u) {
        position += drift;
        line -= 2u;
        gen_store(line, 2, position >> 16);
        position += step;
    }
}

static void place_middle_layers(u32 position, u32 step)
{
    u32 left;
    m68k.a[1] = LAYER_POSITIONS_MIDDLE;
    for (left = MIDDLE_LAYERS; left; left -= 1u) {
        set_carry(position + step < position);
        position += step;
        gen_store(m68k.a[1], 2, position >> 16);
        m68k.a[1] += 2u;
    }
    m68k.d[0] = position;
    m68k.d[1] = LOOP_ENDED;
    m68k.d[2] = step;
    put_codes(codes_of_long(position));
}

static void scroll_mountains(void)
{
    u32 step = shifted_right((gen_load(CAMERA_X, 2) - 0x1300u) << 16, 5u);
    gen_store(BACKGROUND_Y, 2, shifted_right((u32)(s32)(s16)gen_load(CAMERA_Y, 2), 1u));
    place_near_layers(14u * step, 2u * step);
    gen_store(LAYER_POSITIONS_END, 2, step >> 16);
    place_far_layers(shifted_right(step, 1u), step);
    place_middle_layers(step, shifted_right(step, 3u));
    gen_native_charge(346u + 42u * FAR_LAYERS + 4u + 30u + 34u * MIDDLE_LAYERS + 4u + 16u);
}

static void raise_background(void)
{
    u32 rise;
    u32 height;
    if (!is_player_dead()) {
        rise = (gen_load(RISE, 2) + RISE_PER_FRAME) & 0xFFFFu;
        gen_native_charge(32u);
        if (!takes(rise < HIGHEST_RISE)) {
            rise = HIGHEST_RISE;
            gen_native_charge(8u);
        }
        gen_store(RISE, 2, rise);
        m68k.d[0] = is_tick() ? rise << 4 : (u32)share((s32)rise << 4);
        height = gen_load(BACKGROUND_Y, 4) + m68k.d[0];
        gen_store(BACKGROUND_Y, 4, height);
        set_carry(height < m68k.d[0]);
        put_codes(codes_of_long(height) | (height < m68k.d[0] ? C : 0u)
                  | ((height & ~(height - m68k.d[0])) >> 31 ? V : 0u));
        gen_native_charge(52u);
    }
    gen_native_charge(16u);
}

static void swap_lines(u32 lines)
{
    u32 first = gen_load(lines, 2);
    gen_store(lines, 2, gen_load(lines + 2u, 2));
    gen_store(lines + 2u, 2, first);
}

static void scroll_parallax(void)
{
    u32 left;
    u32 drift;
    u32 line = PARALLAX_LAYERS_END;
    u32 position = shifted_right(gen_load(CAMERA_X, 2) << 16, 2u);
    u32 step = shifted_right(position, 4u);
    gen_store(BACKGROUND_Y, 2, gen_load(SHAKE, 2));
    for (left = PARALLAX_LAYERS; left; left -= 1u) {
        line -= 2u;
        gen_store(line, 2, position >> 16);
        position -= step;
    }
    drift = gen_load(PARALLAX_LAYERS_END, 4);
    gen_store(PARALLAX_LAYERS_END, 4, drift + 0x500u);
    drift = s3_drift(drift, 0x500u);
    position = shifted_right(position, 1u);
    for (left = 0u; left < DRIFTING_LAYERS; left += 1u) {
        position += drift;
        drift += 0x500u;
        gen_store(SCROLL_LINES + 2u * left, 2, position >> 16);
        set_carry(position + step < position);
        position += step;
    }
    m68k.a[1] = SCROLL_LINES + 2u * DRIFTING_LAYERS;
    swap_lines(m68k.a[1] - 4u);
    m68k.d[0] = (position & 0xFFFF0000u) | gen_load(m68k.a[1] - 4u, 2);
    m68k.d[1] = step;
    m68k.d[2] = drift;
    m68k.d[3] = LOOP_ENDED;
    put_codes(codes_of_word(m68k.d[0]));
    gen_native_charge(84u + 34u * PARALLAX_LAYERS + 4u + 70u + 58u * DRIFTING_LAYERS + 4u + 60u);
}

static void place_background(u32 left_edge, u32 top_edge)
{
    u32 column = gen_load(CAMERA_X, 2) - left_edge;
    gen_store(BACKGROUND_Y, 2, gen_load(CAMERA_Y, 2) - top_edge + gen_load(RISE, 2));
    gen_store(BACKGROUND_X, 2, column);
    gen_store(FIRST_LAYER, 2, column);
    gen_store(SKYLINE, 2, column);
    gen_native_charge(118u);
}

static void place_distant_background(u32 top_edge)
{
    u32 shake = gen_load(SHAKE, 2);
    u32 height = shifted_right((gen_load(CAMERA_Y, 2) - shake - top_edge) << 16, 4u);
    gen_store(BACKGROUND_Y, 2, ((3u * height) >> 16) + shake);
    gen_store(BACKGROUND_X, 2, 0u);
    gen_store(FIRST_LAYER, 2, 0u);
    gen_store(SKYLINE, 2, 0u);
    gen_native_charge(148u);
}

static void place_clouds(u32 step)
{
    u32 left;
    u32 position = step;
    u32 drift = s3_drift(gen_load(CLOUD_DRIFT, 4), 0x800u);
    m68k.d[1] = drift;
    m68k.d[2] = shifted_right(step, 1u);
    for (left = 0u; left < CLOUDS; left += 1u) {
        put_word(&m68k.d[4], gen_load(CLOUD_OFFSETS + 2u * left, 2));
        position += drift;
        gen_store(CLOUD_LINES + (u32)(s32)(s16)m68k.d[4], 2, position >> 16);
        position += m68k.d[2];
    }
    gen_native_charge(50u + 56u * CLOUDS + 4u);
}

static void offset_lines(void)
{
    u32 left;
    u32 line;
    u32 sum;
    m68k.a[1] = CLOUD_LINES;
    m68k.a[5] = LINE_OFFSETS;
    for (left = CLOUD_LINE_COUNT; left; left -= 1u) {
        line = gen_load(m68k.a[1], 2);
        put_word(&m68k.d[1], gen_load(m68k.a[5], 2));
        sum = line + (m68k.d[1] & 0xFFFFu);
        gen_store(m68k.a[1], 2, sum);
        set_carry(sum > 0xFFFFu);
        put_codes(codes_of_word(sum) | (sum > 0xFFFFu ? C : 0u)
                  | ((line ^ sum) & (m68k.d[1] ^ sum) & WORD_SIGN ? V : 0u));
        m68k.a[1] += 2u;
        m68k.a[5] += 2u;
    }
    m68k.d[0] = LOOP_ENDED;
    m68k.d[3] = LOOP_ENDED;
    gen_native_charge(12u + 30u * CLOUD_LINE_COUNT + 4u + 16u);
}

static void scroll_clouds(void)
{
    u32 left;
    u32 camera;
    u32 position;
    u32 step;
    u32 line = SKYLINE;
    u32 stage = gen_load(BACKGROUND_STAGE, 2);
    gen_native_charge(36u);
    if (!stage) {
        place_distant_background(0u);
    } else if (stage == LAST_STAGE) {
        gen_native_charge(4u);
        place_distant_background(0x500u);
    } else if (stage == 4u) {
        place_background(0x3580u, 0x1E0u);
    } else {
        gen_native_charge(10u);
        place_background(0x3200u, 0x8F0u);
    }
    camera = gen_load(CAMERA_X, 2);
    gen_native_charge(28u);
    if (!takes(gen_load(EVENT_STAGE, 2) != FOLLOWS_EVENT)) {
        camera = gen_load(EVENT_CAMERA_X, 2);
        gen_native_charge(12u);
    }
    position = shifted_right(camera << 16, 1u);
    step = shifted_right(position, 3u);
    for (left = SKY_LAYERS; left; left -= 1u) {
        line -= 2u;
        gen_store(line, 2, position >> 16);
        position -= step;
    }
    gen_native_charge(64u + 34u * SKY_LAYERS + 4u + 12u);
    if (!takes(gen_load(CLOUDS_ARE_HELD, 2))) {
        gen_store(CLOUD_DRIFT, 4, gen_load(CLOUD_DRIFT, 4) + 0x800u);
        gen_native_charge(32u);
    }
    place_clouds(shifted_right(step, 2u));
    offset_lines();
}

void DeformBg_AutoScroll(void)
{
    if (m68k.pc == ENTRY_MOUNTAINS) scroll_mountains();
    else if (m68k.pc == ENTRY_RISE) raise_background();
    else if (m68k.pc == ENTRY_PARALLAX) scroll_parallax();
    else if (m68k.pc == ENTRY_CLOUDS) scroll_clouds();
    else update_shake();
}
