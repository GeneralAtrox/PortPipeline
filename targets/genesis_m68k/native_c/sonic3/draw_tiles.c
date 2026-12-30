/* The level's tile streaming calls: DrawTilesAsYouMove and the background's DrawBgScrollBlock2. */
#include "s3_guest.h"
#define FOREGROUND_DRAW 0x39328u
#define BACKGROUND_DRAW 0x3932Cu

static void find_zone_draw(u32 table)
{
    setw(&D[0], rw(ZONE_ACT));
    setb(&D[0], shift(3, 0, D[0], 2, BYTE));
    setw(&D[0], shift(1, 0, D[0], 3, WORD));
    A[1] = rl(table + extend(D[0]));
}

void DrawTilesAsYouMove(void)
{
    RUN(0x392CC, 0x392D2, 20) {
        ww(AT(0xEE80), rw(AT(0xEE78)));
        tested(rw(AT(0xEE80)), WORD);
    }
    RUN(0x392D2, 0x392D8, 20) {
        ww(AT(0xEE84), rw(AT(0xEE7C)));
        tested(rw(AT(0xEE84)), WORD);
    }
    observe(0x392D8);
    RUN(0x392D8, 0x392F4, 84) {
        A[0] = AT(0xF100);
        A[2] = AT(0x9000);
        A[3] = AT(0x8008);
        setw(&D[7], 0xC000);
        find_zone_draw(FOREGROUND_DRAW);
    }
    call(0x392F4, A[1]);
    RUN(0x392F6, 0x39308, 68) {
        A[3] += 2;
        setw(&D[7], 0xE000);
        find_zone_draw(BACKGROUND_DRAW);
    }
    call(0x39308, A[1]);
    RUN(0x3930A, 0x39316, 40) {
        ww(AT(0xF616), rw(AT(0xEE84)));
        ww(AT(0xF618), rw(AT(0xEE90)));
        tested(rw(AT(0xEE90)), WORD);
    }
    rts(0x39316);
}

void DrawBgScrollBlock2(void)
{
    observe(0x39C42);
    RUN(0x39C42, 0x39C50, 32) {
        A[6] = AT(0xEE8C);
        A[5] = AT(0xEE94);
        setw(&D[1], rw(AT(0xEE90)));
        quick(6, 15);
    }
    call(0x39C50, 0x397E0);
    RUN(0x39C54, 0x39C62, 32) {
        A[6] = AT(0xEE90);
        A[5] = AT(0xEE96);
        setw(&D[1], rw(AT(0xEE8C)));
        quick(6, 21);
    }
    jump(0x39C62, 10, 0x3998E);
}
