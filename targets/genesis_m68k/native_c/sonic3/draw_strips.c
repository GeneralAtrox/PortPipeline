/* DrawStripsFg and its background entry: a plane of strips that scroll apart. a4 lists the strips' heights, a5 their
 * positions, d5 counts them. Every strip's position is rounded to a tile, those on screen get their next row drawn. */
#include "s3_guest.h"
#define LAYOUT_MASK AT(0xEEAC)
enum { LONGEST_LIST = 4000, SCREEN_WIDTH = 0x140, ROWS = 0x15 }; /* clocks for a list, of at most 64 strips */

/* Subroutine 39DBC: the strip whose range the position in d0 falls in */
static void find_strip(void)
{
    while (low(D[0]) >= low(D[2])) {
        addw(&D[2], next_word(&A[4]));
        A[5] += 4;
        gen_native_charge(38);
    }
    setw(&D[1], rw(A[5]));
    D[1] = D[1] << 16 | D[1] >> 16;
    tested(D[1], LONG);
    gen_native_charge(42);
}

static void find_screen_edges(u32 back)
{
    wl(A[7] - 4, back);
    wl(A[7] - 8, 0x39DC2); /* the subroutine calls its own second half */
    setw(&D[2], next_word(&A[4]));
    setw(&D[0], rw(A[6]));
    find_strip();
    addw(&D[0], SCREEN_WIDTH);
    find_strip();
}

static void round_position(void)
{
    setw(&D[0], next_word(&A[6]) & rw(LAYOUT_MASK));
    ww(A[6], D[0]);
    A[6] += 2;
}

static void skip_strips_above(void)
{
    u32 height;
    setw(&D[1], D[6]);
    while (low(D[6]) >= (height = next_word(&A[4]))) {
        setw(&D[6], D[6] - height);
        round_position();
        setw(&D[5], D[5] - 1);
        gen_native_charge(58);
    }
    setw(&D[6], low(height - D[6]) >> 4);
    D[4] = ROWS;
    subw(&D[4], D[6]);
    if (!(m68k.sr & FC)) gen_native_charge(58);
    else {
        D[4] = 0;
        quick(6, ROWS);
        gen_native_charge(64);
    }
}

static void draw_row(void)
{
    push(0x39D78, 24, 8);
    ww(A[7], D[1]);
    ww(A[7] + 2, D[4]);
    ww(A[7] + 4, D[5]);
    ww(A[7] + 6, D[6]);
    push(0x39D7C, 24, 8);
    wl(A[7], A[4]);
    wl(A[7] + 4, A[6]);
    RUN(0x39D80, 0x39D84, 8) A[5] = A[6] + 2;
    call(0x39D84, 0x3998E);
    pop(0x39D88, 28, 8);
    A[4] = rl(A[7] - 8);
    A[6] = rl(A[7] - 4);
    pop(0x39D8C, 28, 8);
    D[1] = extend(rw(A[7] - 8));
    D[4] = extend(rw(A[7] - 6));
    D[5] = extend(rw(A[7] - 4));
    D[6] = extend(rw(A[7] - 2));
    RUN(0x39D90, 0x39D94, 12) {
        A[6] += 4;
        tested(D[4], WORD);
    }
}

static void next_row(void)
{
    if (!gen_run(0x39D94, 0x39D78, 86)) return;
    setw(&D[1], D[1] + (D[6] << 4));
    setw(&D[5], D[5] - 1);
    setw(&D[6], next_word(&A[4]) >> 4);
    setw(&D[0], D[4]);
    subw(&D[4], D[6]);
    if (!(m68k.sr & FC)) {
        gen_native_charge(70);
        return;
    }
    setw(&D[6], D[0]);
    quick(4, 0);
    gen_native_charge(86);
}

static void round_strips_below(void)
{
    u32 strips = low(D[5]);
    RUN(0x39D94, 0x39DBA, 24 + 50*(strips - 1)) {
        while (--strips) round_position();
        setw(&D[5], 1);
        subw(&D[5], 1);
    }
}

void DrawStripsFg(void)
{
    int foreground = m68k.pc == 0x39D1E;
    u32 pc = m68k.pc;
    if (foreground) observe(pc);
    push(pc, 32, 12);
    wl(A[7], D[5]);
    wl(A[7] + 4, A[4]);
    wl(A[7] + 8, A[5]);
    if (gen_run(pc + 4, pc + 12, LONGEST_LIST)) {
        gen_native_charge(68);
        A[6] = AT(foreground ? 0xEE80 : 0xEE8C);
        find_screen_edges(pc + 12);
    }
    RUN(pc + 12, pc + 16, 8) A[5] = AT(foreground ? 0xEE88 : 0xEE94);
    call(pc + 16, 0x39822);
    pop(pc + 20, 36, 12);
    D[5] = rl(A[7] - 12);
    A[4] = rl(A[7] - 8);
    A[6] = rl(A[7] - 4);
    RUN(pc + 24, 0x39D58, foreground ? 22u : 12u) {
        setw(&D[6], rw(AT(foreground ? 0xEE88 : 0xEE94)));
        tested(D[6], WORD);
    }
    if (gen_run(0x39D58, 0x39D78, LONGEST_LIST)) skip_strips_above();
    draw_row();
    while (low(D[4])) {
        next_row();
        draw_row();
    }
    round_strips_below();
    rts(0x39DBA);
}
