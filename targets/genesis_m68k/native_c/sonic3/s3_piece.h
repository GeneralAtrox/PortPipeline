/* What the routines of the SYMBOL_PIECES kind share (native_piece.h of the kit): the guest's calls and stack, and the
 * condition codes of the 68000's arithmetic. Every store goes through the kit, so that a piece can be undone.
 *
 * Nearest existing: s3_guest.h - for the routines that name each run of instructions. */
#pragma once
#include "s3_rate.h"
#define gen_store gen_piece_store
#define set_word(reg, value) ((reg) = ((reg) & 0xFFFF0000u) | ((value) & 0xFFFFu))
#define set_byte(reg, value) ((reg) = ((reg) & 0xFFFFFF00u) | ((value) & 0xFFu))
#define mine(offset, size) gen_load(m68k.a[0] + (offset), size)
#define set_mine(offset, size, value) gen_store(m68k.a[0] + (offset), size, value)
enum { X = 0x10, N = 8, Z = 4, V = 2, C = 1, CODES_BUT_X = 0xF, CODES = 0x1F };
enum { WORD_SIGN = 0x8000, BYTE_SIGN = 0x80, WORD_CARRY = 0x10000, BYTE_CARRY = 0x100 };

static inline void push_long(u32 value)
{
    m68k.a[7] -= 4u;
    gen_store(m68k.a[7], 4, value);
}

/* A guest routine by the JSR or BSR at site, with its clocks */
static inline void call(u32 site, u32 target) { gen_piece_call(site, target); }

/* A subroutine that is part of the C: only its return address goes on the stack. */
static inline void enter(u32 back) { push_long(back); }
static inline void leave(void) { m68k.a[7] += 4u; }

/* MOVEM.l a4-a6,-(a7), the call, and MOVEM.l (a7)+,a4-a6 */
static inline void call_as_object(u32 site, u32 target)
{
    u32 kept[3] = {m68k.a[4], m68k.a[5], m68k.a[6]};
    for (int i = 3; i--;) push_long(kept[i]);
    gen_native_charge(32u);
    call(site, target);
    for (int i = 0; i < 3; ++i) m68k.a[4 + i] = kept[i];
    m68k.a[7] += 12u;
    gen_native_charge(36u);
}

static inline u32 branches(u32 clocks_before, u32 taken, u32 clocks_otherwise)
{
    gen_native_charge(clocks_before + (taken ? 10u : clocks_otherwise));
    return taken;
}

static inline void set_codes(u32 changed, u32 result, u32 codes)
{
    m68k.sr = (u16)((m68k.sr & ~changed) | (result >> 28 & N) | (result == 0u) * Z | codes);
}
static inline void carry(u32 is_carried) { m68k.sr = (u16)((m68k.sr & ~X) | (is_carried ? X : 0)); }

static inline u32 test(int size, u32 value)
{
    set_codes(CODES_BUT_X, value << (32 - 8 * size), 0u);
    return value;
}

static inline u32 sum(int size, u32 value, u32 more)
{
    int unused = 32 - 8 * size;
    u32 one = value << unused, other = more << unused, all = one + other;
    set_codes(CODES, all, (((one ^ all) & (other ^ all)) >> 30 & V) | (all < one) * (X | C));
    return all >> unused;
}

static inline u32 difference(int size, u32 value, u32 less)
{
    int unused = 32 - 8 * size;
    u32 one = value << unused, other = less << unused, left = one - other;
    set_codes(CODES, left, (((one ^ other) & (one ^ left)) >> 30 & V) | (one < other) * (X | C));
    return left >> unused;
}

static inline void compare(int size, u32 value, u32 other)
{
    u32 extend = m68k.sr & X;
    difference(size, value, other);
    m68k.sr = (u16)((m68k.sr & ~X) | extend);
}

/* DBRA on a register */
static inline u32 counts_down(u32 *reg)
{
    u32 left = *reg & 0xFFFFu;
    set_word(*reg, left - 1u);
    gen_native_charge(left ? 10u : 14u);
    return left;
}
