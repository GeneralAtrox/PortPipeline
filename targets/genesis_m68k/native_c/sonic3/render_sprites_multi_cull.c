#include "gen_native.h"

#define PIECE_WIDTHS 0x0001977Eu
#define PIECE_HEIGHTS 0x000197EEu

enum { X = 0x10, N = 8, Z = 4, V = 2, C = 1, CODES = 0x1F };
enum { FLIP_X = 1, FLIP_Y = 2, TILE_FLIP_X = 0x800, TILE_FLIP_Y = 0x1000 };
enum { MOST_PIECES = 80 }; /* the sprite table's size, and what the manifest's clocks are for */
enum { NEAR_EDGE = 0x60, LINE_END = 0x160, COLUMN_END = 0x1C0 };

static void set_word(u32 *reg, u32 value)
{
    *reg = (*reg & 0xFFFF0000u) | (value & 0xFFFFu);
}

static void set_byte(u32 *reg, u32 value)
{
    *reg = (*reg & 0xFFFFFF00u) | (value & 0xFFu);
}

static u32 next_map_byte(void)
{
    u32 value = gen_load(m68k.a[1], 1);
    m68k.a[1] += 1u;
    return value;
}

static u32 next_map_word(void)
{
    u32 value = gen_load(m68k.a[1], 2);
    m68k.a[1] += 2u;
    return value;
}

static void put_sprite_word(u32 value)
{
    gen_store(m68k.a[6], 2, value);
    m68k.a[6] += 2u;
}

static u32 piece_extent(u32 table)
{
    return gen_load(table + (u32)(s32)(s16)m68k.d[6], 1);
}

static u32 place(u32 offset, u32 origin)
{
    u32 sum = (offset & 0xFFFFu) + (origin & 0xFFFFu);
    set_word(&m68k.d[2], sum);
    return sum >> 16 ? X : 0u;
}

static u32 compare_codes(u32 value, u32 limit)
{
    u32 left = value - limit;
    u32 codes = value < limit ? C : 0u;
    if (left & 0x8000u) codes |= N;
    if (left == 0u) codes |= Z;
    if (value & ~left & 0x8000u) codes |= V;
    return codes;
}

static u32 window_codes(u32 end)
{
    u32 position = m68k.d[2] & 0xFFFFu;
    return compare_codes(position, position <= NEAR_EDGE ? NEAR_EDGE : end);
}

static int is_in_window(u32 end)
{
    u32 position = m68k.d[2] & 0xFFFFu;
    if (position <= NEAR_EDGE) return 0;
    gen_native_charge(position < end ? 14u : 16u);
    return position < end;
}

static u32 place_line(u32 flips)
{
    u32 line = (u32)(s32)(s8)next_map_byte();
    if (flips & FLIP_Y) {
        set_byte(&m68k.d[6], gen_load(m68k.a[1], 1));
        if (flips == FLIP_Y) gen_store(m68k.a[6] + 2u, 1, next_map_byte());
        set_byte(&m68k.d[6], piece_extent(PIECE_HEIGHTS));
        line = 0u - line - (m68k.d[6] & 0xFFFFu);
        gen_native_charge(flips & FLIP_X ? 30u : 42u);
    }
    gen_native_charge(34u);
    return place(line, m68k.d[1]);
}

static void put_line_and_size(u32 flips)
{
    u32 size;
    put_sprite_word(m68k.d[2]);
    if (flips != FLIP_Y) {
        size = next_map_byte();
        gen_store(m68k.a[6], 1, size);
        if (flips) set_byte(&m68k.d[6], size);
    }
    m68k.a[6] += 2u;
}

static void put_tile(u32 flips)
{
    u32 tile = next_map_word() + m68k.d[5];
    if (flips & FLIP_X) tile ^= TILE_FLIP_X;
    if (flips & FLIP_Y) tile ^= TILE_FLIP_Y;
    put_sprite_word(tile);
}

static u32 place_column(u32 flips)
{
    u32 column = next_map_word();
    if (flips & FLIP_X) {
        set_byte(&m68k.d[6], piece_extent(PIECE_WIDTHS));
        column = 0u - column - (m68k.d[6] & 0xFFFFu);
        gen_native_charge(112u);
    } else {
        gen_native_charge(flips ? 74u : 78u);
    }
    return place(column, m68k.d[0]);
}

static void observe_column(u32 flips)
{
    if (flips == 0u) gen_observe(0x019702u);
    else if (flips == FLIP_X) gen_observe(0x01975Cu);
    else if (flips == FLIP_Y) gen_observe(0x019834u);
    else gen_observe(0x0197CCu);
}

static void observe_accepted(u32 flips)
{
    if (flips == 0u) gen_observe(0x01970Au);
    else if (flips == FLIP_X) gen_observe(0x019764u);
    else if (flips == FLIP_Y) gen_observe(0x01983Cu);
    else gen_observe(0x0197D4u);
}

static u32 take_sprite_slot(void)
{
    u32 room = m68k.d[7] & 0xFFFFu;
    set_word(&m68k.d[7], room - 1u);
    return compare_codes(room, 1u) | (room == 0u ? X : 0u);
}

static u32 put_piece(u32 flips, u32 *codes)
{
    *codes = place_line(flips);
    if (!is_in_window(LINE_END)) {
        *codes |= window_codes(LINE_END);
        m68k.a[1] += flips == FLIP_Y ? 4u : 5u;
        gen_native_charge(18u);
        return 1u;
    }
    put_line_and_size(flips);
    put_tile(flips);
    *codes = place_column(flips);
    observe_column(flips);
    if (!is_in_window(COLUMN_END)) {
        *codes |= window_codes(COLUMN_END);
        m68k.a[6] -= 6u;
        gen_native_charge(18u);
        return 1u;
    }
    observe_accepted(flips);
    put_sprite_word(m68k.d[2]);
    *codes = take_sprite_slot();
    gen_native_charge(22u);
    return ~*codes & N;
}

void RenderSpritesMultiCull(void)
{
    u32 flips = m68k.d[6] & (FLIP_X | FLIP_Y);
    u32 pieces, codes;
    if ((m68k.d[4] & 0xFFFFu) >= MOST_PIECES) { /* culled pieces take no sprite, so only the count ends a bad frame */
        gen_decline();
        return;
    }
    set_byte(&m68k.d[6], (m68k.d[6] & 0xFFu) >> 2);
    gen_native_charge(flips == FLIP_X || flips == FLIP_Y ? 34u : 36u);
    do {
        if (!put_piece(flips, &codes)) {
            gen_native_charge(18u);
            break;
        }
        pieces = m68k.d[4] & 0xFFFFu;
        set_word(&m68k.d[4], pieces - 1u);
        if (pieces == 0u) gen_native_charge(20u);
    } while (pieces != 0u);
    m68k.sr = (u16)((m68k.sr & ~CODES) | codes);
}
