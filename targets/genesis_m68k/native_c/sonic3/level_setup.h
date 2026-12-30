/* What GameModeLevel does before its loop, from a new level or a restart to the first field. Returns with the machine
 * at 4AC6, where one and two players part.
 *
 * Nearest existing: game_mode_level.c - the loop itself. */
#pragma once
#include "s3_guest.h"
#define LAST_CHECKPOINT AT(0xFE2A)
#define SPECIAL_STAGE_CHECKPOINT AT(0xFE48)
#define PLAYER_MODE AT(0xFF08)
#define DEMO AT(0xFFF0)
#define CHARACTER_LIST 0x5AB0Cu

static void set_byte(u32 a, u32 v) { wb(a, v); tested(v, BYTE); }
static void set_word(u32 a, u32 v) { ww(a, v); tested(v, WORD); }
static void set_long(u32 a, u32 v) { wl(a, v); tested(v, LONG); }

/* MOVE.l d0,(a1)+ and DBRA over a block, in pieces an interrupt can fall between */
static void clear(u32 pc, u32 start, u32 longs)
{
    enum { PIECE = 32 };
    u32 loop = pc + 10, end = pc + 16, left;
    RUN(pc, loop, 20) {
        A[1] = AT(start);
        D[0] = 0;
        setw(&D[1], longs - 1);
        tested(D[1], WORD);
    }
    do {
        left = low(D[1]) + 1;
        u32 n = left > PIECE ? PIECE : left;
        RUN(loop, left > PIECE ? loop : end, 22*n + (left > PIECE ? 0 : 4)) {
            for (u32 i = 0; i < n; ++i, A[1] += 4) wl(A[1], 0);
            tested(0, LONG);
            setw(&D[1], D[1] - n);
        }
    } while (left > PIECE);
}

static void pick_level(void)
{
    u32 checkpoint = byte_at(0x46F8, LAST_CHECKPOINT), special = rb(SPECIAL_STAGE_CHECKPOINT);
    RUN(0x46F8, 0x471E, !checkpoint ? 22u : special ? 82u : 90u) {
        tested(checkpoint, BYTE);
        if (checkpoint) {
            ww(ZONE_ACT, rw(AT(special ? 0xFE4A : 0xFE2C)));
            set_word(AT(0xEE4E), rw(AT(special ? 0xFF9C : 0xFF9A)));
        }
    }
    if (gen_run(0x471E, 0x4750, 144)) {
        u32 zone = rw(ZONE_ACT);
        u32 clocks = 22;
        if (!zone) {
            int second = rw(PLAYER_MODE) == 2;
            clocks = second ? 54 : rb(LAST_CHECKPOINT) ? 72 : 66;
            if (second || rb(LAST_CHECKPOINT)) zone = 0xD00;
        }
        setw(&D[0], zone);
        setb(&D[0], shift(3, 0, D[0], 1, BYTE));
        setw(&D[0], (low(D[0]) >> 4) & 0x1F8);
        setw(&D[1], D[0]);
        setw(&D[0], D[0] + D[0]);
        addw(&D[1], D[0]);
        A[2] = CHARACTER_LIST;
        D[0] = rb(A[2] + extend(D[1]));
        tested(D[0], BYTE);
        gen_native_charge(clocks + 72);
    }
    u32 art = D[0] & 0xFF;
    RUN(0x4750, art ? 0x4752u : 0x4756u, art ? 8u : 10u) {}
    if (art) call(0x4752, 0x1984);
    call(0x4756, 0x4D98);
}

/* The first zone's opening has its own art list, the split screen and Tails theirs. */
static void load_common_art(void)
{
    u32 checkpoint = byte_at(0x475A, LAST_CHECKPOINT), zone = rw(ZONE_ACT), mode = rw(PLAYER_MODE);
    if (!checkpoint && !zone && mode != 2) {
        RUN(0x475A, 0x4774, 76) {
            compared(mode, 2, WORD);
            quick(0, 1);
        }
        call(0x4774, 0x19D0);
        RUN(0x477A, 0x477C, 4) quick(0, 10);
        call(0x477C, 0x1984);
        RUN(0x4780, 0x479A, 10) {}
        return;
    }
    RUN(0x475A, 0x4782, checkpoint ? 22u : zone ? 50u : 74u) {
        if (checkpoint) tested(checkpoint, BYTE);
        else if (zone) compared(zone, 0, WORD);
        else compared(mode, 2, WORD);
    }
    u32 two = word_at(0x4782, TWO_PLAYER);
    RUN(0x4782, 0x4796, two ? 26u : mode == 2 ? 56u : 54u) {
        quick(0, two ? 6u : 1u);
        if (two) tested(two, WORD);
        else {
            compared(mode, 2, WORD);
            if (mode == 2) quick(0, 7);
        }
    }
    call(0x4796, 0x1984);
}

static void set_up_display(void)
{
    static const u16 first[] = {0x8B03, 0x8230, 0x8407, 0x857C, 0x9001, 0x8004, 0x9200, 0x8720, 0x8C81};
    static const u16 split[] = {0x8014, 0x8220, 0x8405};
    RUN(0x4800, 0x4806, 12) A[6] = VDP_CONTROL;
    for (u32 i = 0; i < 9; ++i) device(0x4806 + 4*i, 12, A[6], 2, first[i]);
    u32 cheat = byte_at(0x482A, AT(0xFFD2));
    if (!cheat) {
        RUN(0x482A, 0x484A, 22) tested(0, BYTE);
    } else {
        RUN(0x482A, 0x4836, 36) {
            tested(cheat, BYTE);
            bit_tested(rb(AT(0xF604)) & 32);
        }
        gen_sync(0x4836);
        int held = !(m68k.sr & FZ);
        RUN(0x4836, held ? 0x4838u : 0x483Cu, held ? 8u : 10u) {}
        if (held) device(0x4838, 12, A[6], 2, 0x8C89);
        u32 pad = byte_at(0x483C, AT(0xF604));
        RUN(0x483C, 0x484A, pad & 64 ? 40u : 26u) {
            bit_tested(pad & 64);
            if (pad & 64) set_byte(AT(0xFFFA), 1);
        }
    }
    u32 two = word_at(0x484A, TWO_PLAYER);
    RUN(0x484A, two ? 0x4864u : 0x4886u, two ? 76u : 38u) {
        ww(AT(0xF624), 0x8AFF);
        tested(two, WORD);
        if (two) {
            ww(AT(0xF608), 0x4EF9);
            set_long(AT(0xF60A), 0xFA2);
        }
    }
    if (two) {
        for (u32 i = 0; i < 3; ++i) device(0x4864 + 4*i, 12, A[6], 2, split[i]);
        RUN(0x4870, 0x4876, 16) set_word(AT(0xF624), 0x8A6B);
        device(0x4876, 12, A[6], 2, 0x9003);
        u32 tall = byte_at(0x487A, ZONE_ACT) == 15;
        RUN(0x487A, tall ? 0x4882u : 0x4886u, tall ? 24u : 26u) compared(rb(ZONE_ACT), 15, BYTE);
        if (tall) device(0x4882, 12, A[6], 2, 0x9011);
    }
    device(0x4886, 16, A[6], 2, rw(AT(0xF624)));
}

/* The title card runs the object list by itself until its pieces and the art queue are through. */
static void show_title_card(void)
{
    u32 zone = word_at(0x48DE, ZONE_ACT), mode = rw(PLAYER_MODE), checkpoint = rb(LAST_CHECKPOINT);
    u32 none = !zone && mode != 2 && !checkpoint;
    RUN(0x48DE, none ? 0x4934u : 0x48F2u, zone ? 22u : mode == 2 ? 46u : checkpoint ? 64u : 66u) {
        if (zone) tested(zone, WORD);
        else if (mode == 2) compared(mode, 2, WORD);
        else tested(checkpoint, BYTE);
    }
    if (none) return;
    u32 ending = byte_at(0x48F2, ZONE_ACT) > 0x15;
    RUN(0x48F2, ending ? 0x4934u : 0x4902u, ending ? 26u : 48u) {
        compared(rb(ZONE_ACT), 0x15, BYTE);
        if (!ending) set_long(AT(0xB250), 0x2CA66);
    }
    while (!ending) {
        RUN(0x4902, 0x4908, 16) set_byte(VINT_ROUTINE, 12);
        call(0x4908, 0x1EA4);
        call(0x490E, 0x1FA2);
        call(0x4912, 0x1919E);
        call(0x4918, 0x1938E);
        call(0x491E, 0x1A0A);
        call(0x4922, 0x1DB2);
        u32 pieces = word_at(0x4928, AT(0xB298));
        RUN(0x4928, pieces ? 0x4902u : 0x492Eu, pieces ? 22u : 20u) tested(pieces, WORD);
        if (pieces) continue;
        gen_sync(0x492E);
        u32 queue = rl(AT(0xF680));
        RUN(0x492E, queue ? 0x4902u : 0x4934u, queue ? 26u : 24u) tested(queue, LONG);
        ending = !queue;
    }
}

static void start_music(void)
{
    RUN(0x48BA, 0x48DA, 106) {
        D[0] = rw(ZONE_ACT);
        setb(&D[0], shift(3, 0, D[0], 1, BYTE));
        setw(&D[0], shift(1, 0, D[0], 7, WORD));
        A[1] = 0x4680;
        setb(&D[0], rb(A[1] + D[0]));
        set_word(AT(0xFF90), D[0]);
    }
    call(0x48DA, 0x15E2);
}

static void clear_level_state(void)
{
    static const u16 bytes[] = {0xFE1A, 0xF622, 0xF623, 0xFE65};
    static const u16 words[] = {0xFE08, 0xFE02, 0xFEC8, 0xFECA, 0xFECC, 0xFECE, 0xFEDE};
    static const u16 zero[] = {0xF602, 0xF66A, 0xF604, 0xF606};
    RUN(0x4980, 0x49B4, 144) {
        ww(AT(0xFF7C), rw(AT(0xF606)));
        for (int i = 0; i < 4; ++i) ww(AT(zero[i]), 0);
        wb(AT(0xF7CA), 1);
        wb(AT(0xF7CB), 1);
        wb(AT(0xF711), 0);
        tested(rb(WATER), BYTE);
    }
    u32 water = byte_at(0x49B4, WATER), zone = rb(ZONE_ACT);
    RUN(0x49B4, 0x49DC, !water ? 10u : zone == 1 ? 98u : 58u) {
        if (water) compared(zone, 1, BYTE);
        if (water && zone == 1) {
            wl(AT(0xCF82), 0x1CE62);
            wl(AT(0xB172), 0x37994);
            set_byte(AT(0xB19E), 1);
        }
    }
    u32 checkpoint = byte_at(0x49DC, LAST_CHECKPOINT);
    zone = rb(ZONE_ACT);
    RUN(0x49DC, 0x4A38, 132 + (checkpoint ? 26 : zone >= 0x13 ? 142 : 152)) {
        D[0] = 0;
        if (!checkpoint) {
            compared(zone, 0x13, BYTE);
            ww(AT(0xFE20), 0);
            wl(AT(0xFE22), 0);
            wb(AT(0xFE1B), 0);
            ww(AT(0xFED0), 0);
            wl(AT(0xFED2), 0);
            wb(AT(0xFF96), 0);
            wb(AT(0xFE47), 0);
            if (zone < 0x13) wb(AT(0xFF97), 0);
        }
        for (int i = 0; i < 4; ++i) wb(AT(bytes[i]), 0);
        for (int i = 0; i < 7; ++i) ww(AT(words[i]), 0);
        tested(0, BYTE);
    }
}

static void set_demo_length(void)
{
    u32 demo = word_at(0x4A82, DEMO) & 0x8000, ending = rw(AT(0xFFF4)) == 4;
    RUN(0x4A82, 0x4AA2, !demo ? 38u : ending ? 92u : 78u) {
        ww(AT(0xF614), !demo ? 0x708 : ending ? 0x1FE : 0x21C);
        tested(rw(DEMO), WORD);
        if (demo) compared(rw(AT(0xFFF4)), 4, WORD);
        if (demo && ending) tested(0x1FE, WORD);
    }
}

static void set_up_level(void)
{
    u32 demo = word_at(0x46B0, DEMO) & 0x8000;
    RUN(0x46B0, 0x46BA, 32) {
        wb(GAME_MODE, rb(GAME_MODE) | 0x80);
        tested(rw(DEMO), WORD);
    }
    RUN(0x46BA, demo ? 0x46C2u : 0x46BEu, demo ? 10u : 12u) if (!demo) quick(0, 0xFFFFFFE1);
    if (!demo) call(0x46BE, 0x160A);
    RUN(0x46C2, 0x46C6, 16) set_word(AT(0xFF0E), 0);
    clear(0x46C6, 0xFF10, 0x1B);
    call(0x46D6, 0x19FC);
    call(0x46DA, 0x333E);
    demo = word_at(0x46DE, DEMO) & 0x8000;
    RUN(0x46DE, demo ? 0x479Au : 0x46E6u, demo ? 22u : 24u) tested(rw(DEMO), WORD);
    if (!demo) {
        interrupts(0x46E6, 0x2700);
        call(0x46EA, 0x145E);
        interrupts(0x46EE, 0x2300);
        RUN(0x46F2, 0x46F8, 16) {
            D[0] = 0;
            set_word(AT(0xFE04), 0);
        }
        pick_level();
        load_common_art();
    }
    clear(0x479A, 0xAC00, 0x100);
    clear(0x47AA, 0xB000, 0x800);
    clear(0x47BA, 0xF628, 0x16);
    clear(0x47CA, 0xF700, 0x40);
    clear(0x47DA, 0xFE6E, 0x13);
    clear(0x47EA, 0xFA80, 0x20);
    call(0x47FA, 0x19132);
    set_up_display();
    RUN(0x488A, 0x4898, 44) {
        ww(AT(0xFB00), 0);
        wl(AT(0xFBFC), AT(0xFB00));
        quick(0, 3);
    }
    call(0x4898, 0x3510);
    call(0x489C, 0x5EA0);
    clear(0x48A0, 0xF0A0, 0x18);
    u32 water = byte_at(0x48B0, WATER);
    RUN(0x48B0, water ? 0x48B6u : 0x48BAu, water ? 20u : 22u) tested(water, BYTE);
    if (water) device(0x48B6, 12, A[6], 2, 0x8014);
    if (word_at(0x48BA, DEMO) & 0x8000) {
        RUN(0x48BA, 0x4942, 22) tested(rw(DEMO), WORD);
    } else {
        start_music();
        show_title_card();
        interrupts(0x4934, 0x2700);
        call(0x4938, 0xEC10);
        interrupts(0x493E, 0x2300);
    }
    RUN(0x4942, 0x4944, 4) quick(0, 3);
    call(0x4944, 0x34F4);
    call(0x4948, 0x1A18E);
    call(0x494E, 0x1A478);
    call(0x4954, 0x5E20);
    call(0x4958, 0x1A762);
    interrupts(0x495E, 0x2700);
    call(0x4962, 0x1A75C);
    observe(0x4968);
    interrupts(0x4968, 0x2300);
    call(0x496C, 0x278B8);
    call(0x4972, 0x1097E);
    call(0x4978, 0x58C8);
    call(0x497C, 0x50DE);
    clear_level_state();
    call(0x4A38, 0x58F4);
    RUN(0x4A3C, 0x4A54, 64) {
        wb(AT(0xFE1F), 1);
        wb(AT(0xFE1D), 1);
        wb(AT(0xFE1E), 1);
        set_byte(AT(0xF711), 1);
    }
    call(0x4A54, 0x4DB6);
    call(0x4A58, 0x19CF2);
    call(0x4A5E, 0xF5F2);
    call(0x4A64, 0xF8BE);
    call(0x4A6A, 0x1AE88);
    call(0x4A70, 0x1919E);
    call(0x4A76, 0x1938E);
    call(0x4A7C, 0x26A92);
    set_demo_length();
    call(0x4AA2, 0x5F42);
    clear(0x4AA6, 0xF0A0, 0x18);
    RUN(0x4AB6, 0x4AC2, 32) {
        wb(AT(0xF7CA), 0);
        set_byte(AT(0xF7CB), 0);
    }
    call(0x4AC2, 0x584A);
}
