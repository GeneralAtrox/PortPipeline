/* VInt: the vertical interrupt. It hands over to the routine the main loop asked for, or on a lag field keeps the
 * palette, sound and raster effects of a level going.
 * At a higher rate only a level's main loop runs faster. Everything else waits here, on a lag field, for its next frame. */
#include "s3_guest.h"
#include "s3_rate.h"
#define END_OF_VINT 0x85Au
#define ROUTINES 0x864u
#define LAG_ROUTINE_SET AT(0xF644)

static void read_status(u32 pc)
{
    gen_sync(pc);
    m68k.pc = pc + 6;
    gen_native_charge(16);
    setw(&D[0], gen_device_rd(VDP_CONTROL, 2));
    tested(D[0], WORD);
}

/* On a PAL console the raster work waits for the later blanking. */
static void pal_delay(u32 pc)
{
    u32 pal = byte_at(pc, AT(0xFFF8)) & 64;
    if (!pal) {
        RUN(pc, pc + 16, 26) bit_tested(0);
        return;
    }
    RUN(pc, pc + 12, 32) {
        bit_tested(1);
        setw(&D[0], 0x700);
        tested(0x700, WORD);
    }
    u32 clocks = 10*low(D[0]) + 14;
    RUN(pc + 12, pc + 16, clocks) setw(&D[0], 0xFFFF);
}

static void set_raster_flag(u32 pc)
{
    RUN(pc, pc + 6, 16) {
        ww(LAG_ROUTINE_SET, 1);
        tested(1, WORD);
    }
}

static void finish_lag(u32 pc)
{
    call(pc, 0x1340);
    device(pc + 4, 20, Z80_BUS, 2, 0);
    RUN(pc + 12, END_OF_VINT, 10) {}
}

static void water_lag(void)
{
    read_status(0x8D2);
    pal_delay(0x8D8);
    set_raster_flag(0x8E8);
    device(0x8EE, 20, Z80_BUS, 2, 0x100);
    wait_for_z80(0x8F6);
    u32 under = byte_at(0x900, AT(0xF64E));
    RUN(0x900, under ? 0x92Cu : 0x906u, under ? 22u : 20u) tested(under, BYTE);
    if (under) transfer(0x92C, 0x94009340, 0x96F89540, 0xC000, 0x80);
    else {
        transfer(0x906, 0x94009340, 0x96FE9500, 0xC000, 0x80);
        RUN(0x92A, 0x950, 10) {}
    }
    device(0x950, 16, A[5], 2, rw(AT(0xF624)));
    finish_lag(0x954);
}

static void split_screen_lag(void)
{
    device(0x9A0, 28, VDP_CONTROL, 4, 0x40000010);
    device(0x9AA, 32, VDP_DATA, 4, rl(AT(0xF616)));
    u32 half = word_at(0x9B2, SCREEN_HALF);
    RUN(0x9B2, half ? 0x9B8u : 0x9DEu, half ? 20u : 22u) tested(half, WORD);
    if (!half) {
        transfer(0x9DE, 0x94019340, 0x96BC9540, 0x7800, 0x83);
        return;
    }
    transfer(0x9B8, 0x94019340, 0x96FC9500, 0x7800, 0x83);
    RUN(0x9DC, 0xA02, 10) {}
}

static void dry_lag(void)
{
    read_status(0x964);
    pal_delay(0x96A);
    set_raster_flag(0x97A);
    device(0x980, 24, VDP_CONTROL, 2, rw(AT(0xF624)));
    device(0x988, 20, Z80_BUS, 2, 0x100);
    wait_for_z80(0x990);
    u32 two = word_at(0x99A, TWO_PLAYER);
    RUN(0x99A, two ? 0x9A0u : 0xA02u, two ? 20u : 22u) tested(two, WORD);
    if (two) split_screen_lag();
    finish_lag(0xA02);
}

static void lag_field(void)
{
    static const u8 level_modes[] = {0x88, 0x8C, 8, 12};
    u32 mode = byte_at(0x886, GAME_MODE), n = 0;
    while (n < 4 && mode != level_modes[n]) ++n;
    if (n == 4) {
        RUN(0x886, 0x8AA, 112) {
            ww(AT(0xF628), rw(AT(0xF628)) + 1);
            alu_add(1, low(rw(AT(0xF628)) - 1), WORD, 0, 0);
            compared(mode, 12, BYTE);
        }
        device(0x8AA, 20, Z80_BUS, 2, 0x100);
        wait_for_z80(0x8B2);
        finish_lag(0x8BC);
        return;
    }
    RUN(0x886, 0x8CA, 42 + 24*n) {
        ww(AT(0xF628), alu_add(1, rw(AT(0xF628)), WORD, 0, 0));
        compared(mode, level_modes[n], BYTE);
    }
    u32 water = byte_at(0x8CA, WATER);
    RUN(0x8CA, water ? 0x8D2u : 0x964u, water ? 24u : 22u) tested(water, BYTE);
    if (water) water_lag();
    else dry_lag();
}

static void main_loop_field(void)
{
    u32 blank;
    do {
        read_status(0x810);
        blank = D[0] & 8;
        RUN(0x816, blank ? 0x81Cu : 0x810u, blank ? 16u : 18u) {
            setw(&D[0], blank);
            tested(blank, WORD);
        }
    } while (!blank);
    device(0x81C, 28, VDP_CONTROL, 4, 0x40000010);
    device(0x826, 32, VDP_DATA, 4, rl(AT(0xF616)));
    pal_delay(0x82E);
    RUN(0x83E, 0x856, 66) {
        setb(&D[0], rb(VINT_ROUTINE));
        wb(VINT_ROUTINE, 0);
        ww(LAG_ROUTINE_SET, 1);
        setw(&D[0], rw(ROUTINES + (D[0] & 0x3E)));
        tested(D[0], WORD);
    }
    call(0x856, ROUTINES + extend(D[0]));
}

void VInt(void)
{
    if (s3_pass) s3_stop_pass(); /* a pass ends long before the next field: the guest has left its loop */
    observe(0x802);
    RUN(0x802, 0x804, 4) {}
    push(0x804, 128, 60);
    for (u32 i = 0; i < 15; ++i) wl(A[7] + 4*i, i < 8 ? D[i] : A[i-8]);
    u32 routine = byte_at(0x808, VINT_ROUTINE), is_between = s3_is_between();
    if (is_between && !S3->looping) routine = 0;
    RUN(0x808, routine ? 0x810u : 0x886u, routine ? 24u : 22u) tested(routine, BYTE);
    if (routine) main_loop_field();
    else lag_field();
    RUN(0x85A, 0x85E, 24) if (!is_between) wl(AT(0xFE0C), alu_add(1, rl(AT(0xFE0C)), LONG, 0, 0));
    pop(0x85E, 132, 60);
    for (u32 i = 0; i < 15; ++i) *(i < 8 ? &D[i] : &A[i-8]) = rl(A[7] - 60 + 4*i);
    pop(0x862, 20, 6);
    u32 to = rl(A[7] - 4);
    set_sr(rw(A[7] - 6));
    gen_leave(to);
}
