/* VIntLevel: a level's vertical interrupt routine. Palette, scroll and sprite transfers, then the plane tiles. The
 * second entry skips the test for the special stage.
 * At a higher rate the clock, the score line and the demo's timer (0xBF0) go on in the first field of a frame only. */
#include "s3_guest.h"
#include "s3_rate.h"
#define UPDATE_CONTROLS 0x1372u
#define UPDATE_SOUND 0x1340u
#define DO_UPDATES 0x1E7Au

static void send_sprites(void)
{
    u32 two = word_at(0xB42, TWO_PLAYER);
    RUN(0xB42, two ? 0xB48u : 0xB84u, two ? 20u : 22u) tested(two, WORD);
    if (two) {
        u32 flip = word_at(0xB48, AT(0xEF3E));
        RUN(0xB48, 0xB58, flip ? 56u : 22u) {
            tested(flip, WORD);
            if (flip) {
                ww(AT(0xEF3E), 0);
                ww(SCREEN_HALF, ~rw(SCREEN_HALF));
                tested(rw(SCREEN_HALF), WORD);
            }
        }
        u32 half = word_at(0xB58, SCREEN_HALF);
        RUN(0xB58, half ? 0xB84u : 0xB5Eu, half ? 22u : 20u) tested(half, WORD);
        if (!half) {
            transfer(0xB5E, 0x94019340, 0x96BC9540, 0x7800, 0x83);
            RUN(0xB82, 0xBA8, 10) {}
            return;
        }
    }
    transfer(0xB84, 0x94019340, 0x96FC9500, 0x7800, 0x83);
}

void VIntLevel(void)
{
    if (m68k.pc == 0xAAA) {
        u32 mode = byte_at(0xAAA, GAME_MODE), special = mode == 0x34;
        RUN(0xAAA, special ? 0xEAEu : 0xAB4u, special ? 26u : 28u) compared(mode, 0x34, BYTE);
        if (special) {
            gen_leave(0xEAE);
            return;
        }
    }
    device(0xAB4, 20, Z80_BUS, 2, 0x100);
    wait_for_z80(0xABC);
    call(0xAC6, UPDATE_CONTROLS);
    u32 under = byte_at(0xACA, AT(0xF64E));
    RUN(0xACA, under ? 0xAF6u : 0xAD0u, under ? 22u : 20u) tested(under, BYTE);
    if (under) transfer(0xAF6, 0x94009340, 0x96F89540, 0xC000, 0x80);
    else {
        transfer(0xAD0, 0x94009340, 0x96FE9500, 0xC000, 0x80);
        RUN(0xAF4, 0xB1A, 10) {}
    }
    device(0xB1A, 16, A[5], 2, rw(AT(0xF624)));
    transfer(0xB1E, 0x940193C0, 0x96F09500, 0x7000, 0x83);
    send_sprites();
    call(0xBA8, 0x1812);
    RUN(0xBAC, 0xBB2, 28) {
        wl(AT(0xEE3A), rl(AT(0xF61E)));
        tested(rl(AT(0xEE3A)), LONG);
    }
    call(0xBB2, 0x396B6);
    call(0xBB8, 0x39618);
    observe(0xBBE);
    call(0xBBE, UPDATE_SOUND);
    device(0xBC2, 20, Z80_BUS, 2, 0);
    interrupts(0xBCA, 0x2300);
    u32 water = byte_at(0xBCE, WATER);
    RUN(0xBCE, water ? 0xBD4u : 0xBE8u, water ? 20u : 22u) tested(water, BYTE);
    if (water) {
        u32 line = byte_at(0xBD4, AT(0xF625)), late = line >= 0x5C;
        RUN(0xBD4, late ? 0xBE8u : 0xBE2u, late ? 26u : 40u) {
            compared(line, 0x5C, BYTE);
            if (!late) {
                if (!s3_is_between()) wb(AT(0xF64F), 1);
                tested(1, BYTE);
            }
        }
        if (!late) { /* too close to the water line: the raster interrupt does the updates */
            jump(0xBE2, 12, DO_UPDATES);
            return;
        }
    }
    if (!s3_is_between()) call(0xBE8, 0xBF0);
    jump(0xBEA, 12, DO_UPDATES);
}
