/* One object of a display list to the sprite table. One player, and the two halves of a split screen, differ in where
 * they stand in ROM, what they skip and how a position becomes a screen coordinate.
 *
 * Nearest existing: render_sprites.c - the lists themselves. */
#pragma once
#include "s3_guest.h"
#define DISPLAY_LISTS AT(0xAC00)
#define END_OF_LISTS AT(0xB000)
#define WRAP_X AT(0xEEA8)
#define WRAP_Y AT(0xEEAA)
#define DRAW_PIECES 0x195CEu
#define DRAW_CULLED_PIECES 0x196D2u
enum { ONE, TOP, BOTTOM };
enum { OBJECT = 480 }; /* clocks of one object up to its first piece */

typedef struct {
    int kind;
    u32 object, done, call_pieces, call_main, main_drawn, parts, part, call_part, part_done;
} Pass;
static const Pass passes[] = {
    {ONE, 0x193C2, 0x1944E, 0x1944A, 0x19572, 0x19576, 0x1957E, 0x1958C, 0x195BE, 0x195C4},
    {TOP, 0x1988A, 0x19924, 0x19920, 0x19AC0, 0x19AC4, 0x19ACC, 0x19ADA, 0x19B0A, 0x19B10},
    {BOTTOM, 0x1998C, 0x19A24, 0x19A20, 0x19B8C, 0x19B90, 0x19B98, 0x19BA6, 0x19BDA, 0x19BE0},
};

static int minus(void) { return m68k.sr & FN; }
static int carry(void) { return m68k.sr & FC; }
static int at_least(void) { return !(m68k.sr & FN) == !(m68k.sr & FV); }
static int out(u32 clocks) { gen_native_charge(clocks); return 0; }

/* kept: a branch not taken, 8 clocks with a short displacement and 12 with a long one */
static int level_object_in_view(u32 kept)
{
    D[2] = rb(A[0] + 7);
    subw(&D[0], rw(A[3]));
    setw(&D[3], D[0]);
    addw(&D[3], D[2]);
    if (minus()) return out(42);
    setw(&D[3], D[0]);
    subw(&D[3], D[2]);
    compared(D[3], 0x140, WORD);
    if (at_least()) return out(32 + kept + 26);
    addw(&D[0], 0x80);
    subw(&D[1], rw(A[3] + 4));
    setb(&D[2], rb(A[0] + 6));
    addw(&D[1], D[2]);
    setw(&D[1], D[1] & rw(WRAP_Y));
    setw(&D[3], D[2]);
    addw(&D[2], D[2]);
    addw(&D[2], 0xE0);
    compared(D[1], D[2], WORD);
    if (!carry()) return out(48 + 2*kept + 78);
    addw(&D[1], 0x80);
    subw(&D[1], D[3]);
    gen_native_charge(48 + 68 + 3*kept + 12);
    return 1;
}

static int screen_object_in_view(void)
{
    static const u16 size[] = {0x140, 0xE0};
    gen_native_charge(16);
    D[2] = 0;
    for (int axis = 0; axis < 2; ++axis) {
        setb(&D[2], rb(A[0] + 7 - axis));
        subw(&D[axis], 0x80);
        setw(&D[3], D[axis]);
        addw(&D[3], D[2]);
        if (minus()) return out(26);
        setw(&D[3], D[axis]);
        subw(&D[3], D[2]);
        compared(D[3], size[axis], WORD);
        if (at_least()) return out(54);
        addw(&D[axis], 0x80);
        gen_native_charge(axis ? 74 : 64 + 12);
    }
    return 1;
}

static int half_screen_in_view(u32 kept)
{
    static const u16 size[] = {0x140, 0x70};
    for (int axis = 0; axis < 2; ++axis) {
        subw(&D[axis], rw(A[3] + 4*axis));
        D[2] = rb(A[0] + 7 - axis);
        addw(&D[axis], D[2]);
        setw(&D[axis], D[axis] & rw(axis ? WRAP_Y : WRAP_X));
        setw(&D[3], D[2]);
        addw(&D[2], D[2]);
        addw(&D[2], size[axis]);
        compared(D[axis], D[2], WORD);
        if (!carry()) return out(axis ? 74 : 70);
        addw(&D[axis], 0x80);
        subw(&D[axis], D[3]);
        gen_native_charge((axis ? 76 : 72) + kept);
    }
    return 1;
}

static int in_view(const Pass *p, u32 kept)
{
    return p->kind == ONE ? level_object_in_view(kept) : half_screen_in_view(kept);
}

/* The object is on screen. Out of sprites, nothing more of it is drawn. */
static int mark_shown(u32 kept)
{
    wb(A[0] + 4, rb(A[0] + 4) | 0x80);
    tested(D[7], WORD);
    if (minus()) return out(34);
    gen_native_charge(24 + kept);
    return 1;
}

/* The piece list of a mapping frame. 0: it has none */
static int open_frame(void)
{
    addw(&D[4], D[4]);
    A[1] += extend(rw(A[1] + extend(D[4])));
    setw(&D[4], next_word(&A[1]));
    subw(&D[4], 1);
    gen_native_charge(minus() ? 44u : 42u);
    return !minus();
}

static void draw_simple(const Pass *p)
{
    bit_tested(D[6] & 4);
    gen_native_charge(D[6] & 4 ? 18u : 20u);
    if ((D[6] & 4) && !in_view(p, 8)) return;
    if (p->kind == BOTTOM) {
        addw(&D[1], 0x70);
        gen_native_charge(8);
    }
    if (!mark_shown(8)) return;
    A[1] = rl(A[0] + 12);
    quick(4, 0);
    bit_tested(D[6] & 32);
    gen_native_charge(D[6] & 32 ? 40u : 38u);
    if (!(D[6] & 32)) {
        setb(&D[4], rb(A[0] + 34));
        gen_native_charge(12);
        if (!open_frame()) return;
    }
    setw(&D[5], rw(A[0] + 10));
    tested(D[5], WORD);
    gen_native_charge(12);
    call(p->call_pieces, DRAW_PIECES);
}

/* A part has its own position and mapping frame, all share the object's art. */
static void place_part(const Pass *p)
{
    setw(&D[0], next_word(&A[0]));
    setw(&D[1], next_word(&A[0]));
    if (p->kind == ONE) {
        gen_native_charge(D[6] & 4 ? 34u + 48u : 36u);
        bit_tested(D[6] & 4);
        if (!(D[6] & 4)) return;
    } else gen_native_charge(p->kind == TOP ? 76u : 84u);
    setw(&D[0], D[0] - rw(A[3]) + 0x80);
    setw(&D[1], (D[1] - rw(A[3] + 4) + 0x80) & rw(WRAP_Y));
    if (p->kind == ONE) return;
    setw(&D[0], D[0] & rw(WRAP_X));
    if (p->kind == BOTTOM) setw(&D[1], D[1] + 0x70);
}

static void draw_parts(const Pass *p)
{
    u32 count = word_at(p->parts, A[0] + 22);
    RUN(p->parts, count ? p->part : p->done, count ? 36u : 26u) {
        setw(&D[3], count);
        subw(&D[3], 1);
        if (count) A[0] += 24;
    }
    if (!count) return;
    for (;;) {
        if (gen_run(p->part, p->part_done, 200)) {
            place_part(p);
            A[0] += 1;
            D[4] = rb(A[0]);
            A[0] += 1;
            A[1] = A[2];
            gen_native_charge(24);
            if (open_frame()) {
                gen_native_charge(8);
                A[7] -= 2;
                ww(A[7], D[6]);
                tested(D[6], WORD);
                call(p->call_part, DRAW_CULLED_PIECES);
                pop(p->call_part + 4, 8, 2);
                setw(&D[6], rw(A[7] - 2));
                tested(D[6], WORD);
            }
        }
        u32 full = D[7] & 0x8000, last = full || !low(D[3]);
        RUN(p->part_done, last ? p->done : p->part, !last ? 14u : full ? 26u : 28u) {
            tested(D[7], WORD);
            if (!full) setw(&D[3], D[3] - 1);
        }
        if (last) return;
    }
}

static void draw_multi(const Pass *p)
{
    if (p->kind == ONE) {
        bit_tested(D[6] & 4);
        gen_native_charge(D[6] & 4 ? 20u : 18u);
        if (!(D[6] & 4) ? !screen_object_in_view() : !in_view(p, 12)) return;
    } else {
        if (!in_view(p, 12)) return;
        if (p->kind == BOTTOM) { /* one ADDI of $F0 in place of $80 */
            addw(&D[1], D[3] + 0x70);
            subw(&D[1], D[3]);
        }
    }
    if (!mark_shown(12)) return;
    setw(&D[5], rw(A[0] + 10));
    A[2] = rl(A[0] + 12);
    D[4] = rb(A[0] + 34);
    tested(D[4], BYTE);
    gen_native_charge(D[4] ? 52u : 54u);
    if (D[4]) {
        A[1] = A[2];
        gen_native_charge(4);
        if (open_frame()) {
            setw(&D[3], D[6]);
            tested(D[3], WORD);
            gen_native_charge(4);
            call(p->call_main, DRAW_CULLED_PIECES);
            RUN(p->main_drawn, p->main_drawn + 2, 4) {
                setw(&D[6], D[3]);
                tested(D[6], WORD);
            }
            u32 full = D[7] & 0x8000;
            RUN(p->main_drawn + 2, full ? p->done : p->parts, full ? 14u : 16u) tested(D[7], WORD);
            if (full) return;
        }
    }
    draw_parts(p);
}

static void draw_object(const Pass *p)
{
    if (!gen_run(p->object, p->done, OBJECT)) return;
    A[0] = extend(next_word(&A[4]));
    if (p->kind != BOTTOM) {
        wb(A[0] + 4, rb(A[0] + 4) & 0x7F);
        gen_native_charge(20);
    }
    setb(&D[6], rb(A[0] + 4));
    tested(D[6], BYTE);
    gen_native_charge(20);
    if (p->kind == ONE) gen_observe(0x193CE);
    else {
        u32 other = D[6] & (p->kind == TOP ? 16 : 8);
        bit_tested(other);
        gen_native_charge(other ? 20u : 22u);
        if (other) return;
    }
    setw(&D[0], rw(A[0] + 16));
    setw(&D[1], rw(A[0] + 20));
    tested(D[1], WORD);
    bit_tested(D[6] & 64);
    gen_native_charge(D[6] & 64 ? 44u : 46u);
    if (D[6] & 64) draw_multi(p);
    else draw_simple(p);
}
