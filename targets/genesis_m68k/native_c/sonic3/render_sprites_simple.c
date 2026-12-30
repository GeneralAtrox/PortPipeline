#include "gen_native.h"

#define PIECE_WIDTHS 0x0001963Au
#define PIECE_HEIGHTS 0x0001968Au

enum { X = 0x10, N = 8, Z = 4, V = 2, C = 1, CODES = 0x1F };
enum { FLIP_X = 1, FLIP_Y = 2, TILE_FLIP_X = 0x800, TILE_FLIP_Y = 0x1000, SCREEN_MASK = 0x1FF };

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

static void put_line_and_size(u32 flips)
{
    u32 line = (u32)(s32)(s8)next_map_byte();
    u32 size = next_map_byte();
    if (flips) set_byte(&m68k.d[6], size);
    if (flips & FLIP_Y) {
        set_byte(&m68k.d[6], piece_extent(PIECE_HEIGHTS));
        line = 0u - line - (m68k.d[6] & 0xFFFFu);
        if (flips & FLIP_X) set_byte(&m68k.d[6], size);
    }
    put_sprite_word(line + m68k.d[1]);
    gen_store(m68k.a[6], 1, size);
    m68k.a[6] += 2u;
}

static void put_tile(u32 flips)
{
    u32 tile = next_map_word() + m68k.d[5];
    if (flips & FLIP_X) tile ^= TILE_FLIP_X;
    if (flips & FLIP_Y) tile ^= TILE_FLIP_Y;
    put_sprite_word(tile);
}

static u32 screen_column(u32 flips)
{
    u32 column = next_map_word();
    if (flips & FLIP_X) {
        set_byte(&m68k.d[6], piece_extent(PIECE_WIDTHS));
        column = 0u - column - (m68k.d[6] & 0xFFFFu);
    }
    return column + m68k.d[0];
}

static void observe_column(u32 flips)
{
    if (flips == 0u) gen_observe(0x0195EEu);
    else if (flips == FLIP_X) gen_observe(0x019628u);
    else if (flips == FLIP_Y) gen_observe(0x0196C0u);
    else gen_observe(0x019678u);
}

static u32 piece_clocks(u32 flips)
{
    if (flips == 0u) return 116u;
    if (flips == FLIP_X) return 150u;
    if (flips == FLIP_Y) return 154u;
    return 180u;
}

static u32 count_down_codes(u32 before)
{
    u32 codes = 0u;
    if (before == 0u) codes |= X | C;
    if (before == 1u) codes |= Z;
    if (before == 0x8000u) codes |= V;
    if ((before - 1u) & 0x8000u) codes |= N;
    return codes;
}

static void put_piece(u32 flips)
{
    put_line_and_size(flips);
    put_tile(flips);
    set_word(&m68k.d[2], screen_column(flips));
    observe_column(flips);
    set_word(&m68k.d[2], m68k.d[2] & SCREEN_MASK);
    gen_native_charge(piece_clocks(flips));
    if ((m68k.d[2] & 0xFFFFu) == 0u) {
        set_word(&m68k.d[2], 1u);
        gen_native_charge(2u);
    }
    put_sprite_word(m68k.d[2]);
}

void RenderSpritesSimple(void)
{
    u32 flips = m68k.d[6] & (FLIP_X | FLIP_Y);
    u32 room, pieces, codes;
    set_byte(&m68k.d[6], (m68k.d[6] & 0xFFu) >> 2);
    gen_native_charge(flips == FLIP_X || flips == FLIP_Y ? 34u : 36u);
    do {
        put_piece(flips);
        room = m68k.d[7] & 0xFFFFu;
        codes = count_down_codes(room);
        set_word(&m68k.d[7], room - 1u);
        if (codes & N) {
            gen_native_charge(18u);
            break;
        }
        pieces = m68k.d[4] & 0xFFFFu;
        set_word(&m68k.d[4], pieces - 1u);
        if (pieces == 0u) gen_native_charge(20u);
    } while (pieces != 0u);
    m68k.sr = (u16)((m68k.sr & ~CODES) | codes);
}
