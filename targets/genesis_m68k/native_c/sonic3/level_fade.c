/* LevelDemoFade: the level runs on for a second while the palette fades. One copy each for one and two players. */
#include "s3_guest.h"
#define FADE_TIME AT(0xF614)
#define FADE_STEP AT(0xF794)

void LevelDemoFade(void)
{
    u32 at = m68k.pc;
    RUN(at, at + 0x10, 48) {
        ww(FADE_TIME, 60);
        ww(AT(0xF626), 0x3F);
        ww(FADE_STEP, 0);
        tested(0, WORD);
    }
    for (;;) {
        RUN(at + 0x10, at + 0x16, 16) {
            wb(VINT_ROUTINE, 8);
            tested(8, BYTE);
        }
        call(at + 0x16, 0x1FA2);
        call(at + 0x1A, 0x5874);
        call(at + 0x1E, 0x1919E);
        call(at + 0x24, 0x1A478);
        call(at + 0x2A, 0x392CC);
        call(at + 0x30, 0x1938E);
        call(at + 0x36, 0x19CF2);
        call(at + 0x3C, 0x1DB2);
        u32 step = low(word_at(at + 0x42, FADE_STEP) - 1);
        RUN(at + 0x42, step & 0x8000 ? at + 0x4E : at + 0x52, step & 0x8000 ? 40u : 26u) {
            ww(FADE_STEP, alu_sub(1, rw(FADE_STEP), WORD, 0, 0));
            if (step & 0x8000) {
                ww(FADE_STEP, 2);
                tested(2, WORD);
            }
        }
        if (step & 0x8000) call(at + 0x4E, 0x335E);
        u32 left = word_at(at + 0x52, FADE_TIME);
        RUN(at + 0x52, left ? at + 0x10 : at + 0x58, left ? 22u : 20u) tested(left, WORD);
        if (!left) break;
    }
    rts(at + 0x58);
}
