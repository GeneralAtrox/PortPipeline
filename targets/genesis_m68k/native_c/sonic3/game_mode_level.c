/* GameModeLevel: a level from its set-up to the end of its loop. The loops are entries of their own, so a state loaded
 * in the middle of a level is back in this C within a field. So is the end of the wait in each loop, because at a higher
 * rate a state made there must not come back to the cartridge's own pass, which is a whole frame long. */
#include "level_setup.h"
#include "s3_rate.h"
#define LOOP 0x4B0Cu
#define SPLIT_LOOP 0x4C5Au
#define WAITED 0x4B20u
#define RESTART 0x46B0u
#define RESTART_LEVEL AT(0xFE02)
#define DEMO_TIME AT(0xF614)
#define LEVEL_FRAMES AT(0xFE04)
#define SPLIT_SPEED AT(0xFF7E)
#define SPLIT_PHASE AT(0xFF7C)

static void clear_mode_flag(u32 pc, u32 to, u32 clocks)
{
    RUN(pc, to, clocks) {
        u32 mode = rb(GAME_MODE);
        ww(AT(0xEE50), 0x16);
        if (pc == 0x4AF4) {
            ww(AT(0xB27E), 0x16);
            set_byte(LAST_CHECKPOINT, rb(LAST_CHECKPOINT) & 0x7F);
        } else set_word(SPLIT_PHASE, 0);
        wb(GAME_MODE, mode & 0x7F);
        bit_tested(mode & 0x80);
    }
}

static void count_frame(u32 pc)
{
    RUN(pc, pc + 4, 16) ww(LEVEL_FRAMES, alu_add(1, rw(LEVEL_FRAMES), WORD, 0, 0));
}

static void wait_for_field(u32 pc)
{
    call(pc, 0x166E);
    RUN(pc + 4, pc + 10, 16) set_byte(VINT_ROUTINE, 8);
    call(pc + 10, 0x1EA4);
    call(pc + 16, 0x1FA2);
    count_frame(pc + 20);
}

static int restarts(u32 pc)
{
    u32 restart = word_at(pc, RESTART_LEVEL);
    RUN(pc, restart ? RESTART : pc + 8, restart ? 22u : 24u) tested(restart, WORD);
    return restart != 0;
}

/* The end of a pass of either loop. 0: the routine is left, by its return or into the demo's fade */
static int goes_on(u32 pc, u32 loop)
{
    u32 mode = byte_at(pc, GAME_MODE);
    RUN(pc, mode == 8 ? pc + 0x14 : pc + 8, mode == 8 ? 26u : 24u) compared(mode, 8, BYTE);
    if (mode != 8) {
        mode = byte_at(pc + 8, GAME_MODE);
        RUN(pc + 8, mode == 12 ? loop : pc + 0x12, mode == 12 ? 26u : 28u) compared(mode, 12, BYTE);
        if (mode == 12) return 1;
        rts(pc + 0x12);
        return 0;
    }
    u32 restart = word_at(pc + 0x14, RESTART_LEVEL), time = 0;
    RUN(pc + 0x14, restart ? pc + 0x32 : pc + 0x1A, restart ? 22u : 20u) tested(restart, WORD);
    if (!restart) {
        time = word_at(pc + 0x1A, DEMO_TIME);
        RUN(pc + 0x1A, time ? pc + 0x20 : pc + 0x32, time ? 20u : 22u) tested(time, WORD);
    }
    if (time) {
        mode = byte_at(pc + 0x20, GAME_MODE);
        RUN(pc + 0x20, mode == 8 ? loop : pc + 0x30, mode == 8 ? 26u : 44u) {
            compared(mode, 8, BYTE);
            if (mode != 8) set_byte(GAME_MODE, 0);
        }
        if (mode == 8) return 1;
        rts(pc + 0x30);
        return 0;
    }
    mode = byte_at(pc + 0x32, GAME_MODE);
    RUN(pc + 0x32, mode == 8 ? pc + 0x40 : pc + 0x42, mode == 8 ? 40u : 26u) {
        compared(mode, 8, BYTE);
        if (mode == 8) set_byte(GAME_MODE, 0);
    }
    if (mode == 8) rts(pc + 0x40);
    else gen_leave(pc + 0x42);
    return 0;
}

static void start_loop(void)
{
    u32 zone = word_at(0x4ACE, ZONE_ACT), checkpoint = rb(LAST_CHECKPOINT), plays = zone || checkpoint;
    u32 early = rb(ZONE_ACT) < 14, clocks = zone ? 22 : checkpoint ? 40 : 42;
    RUN(0x4ACE, plays && early ? 0x4AE2u : 0x4AE8u, clocks + (!plays ? 0 : early ? 24 : 26)) {
        if (plays) compared(rb(ZONE_ACT), 14, BYTE);
        else tested(checkpoint, BYTE);
    }
    if (plays && early) call(0x4AE2, 0x543F4);
    RUN(0x4AE8, 0x4AEE, 16) set_word(AT(0xF626), 0x202F);
    call(0x4AEE, 0x3306);
    clear_mode_flag(0x4AF4, LOOP, 72);
}

/* 1: the level starts over */
static int run_level(u32 has_waited)
{
    do {
        if (has_waited) count_frame(WAITED);
        else wait_for_field(LOOP);
        has_waited = 0;
        call(0x4B24, 0x5874);
        call(0x4B28, 0x332A);
        call(0x4B2E, 0x3A064);
        call(0x4B34, 0x1919E);
        if (restarts(0x4B3A)) return 1;
        call(0x4B42, 0x1A478);
        call(0x4B48, 0x392CC);
        call(0x4B4E, 0x50DE);
        call(0x4B52, 0x50BA);
        call(0x4B56, 0xF5F2);
        call(0x4B5C, 0x26A92);
        call(0x4B62, 0x1A0A);
        call(0x4B66, 0x1DB2);
        call(0x4B6C, 0x594A);
        call(0x4B70, 0x59E0);
        call(0x4B74, 0x1938E);
        call(0x4B7A, 0x19CF2);
    } while (goes_on(0x4B80, LOOP));
    return 0;
}

/* The same loop at a higher rate (s3_level_pass.c). 1: the level starts over */
static int run_fast_level(u32 has_waited)
{
    int restart = 0;
    if (!has_waited || !S3->looping) *S3 = (S3Rate){.looping = 1};
    do {
        if (!has_waited) {
            call(LOOP, 0x166E);
            RUN(LOOP + 4, LOOP + 10, 16) set_byte(VINT_ROUTINE, 8);
            if (!s3_is_between()) call(LOOP + 10, 0x1EA4);
            call(LOOP + 16, 0x1FA2);
        }
        has_waited = 0;
        s3_begin_pass();
        restart = rw(RESTART_LEVEL) != 0;
        if (restart) s3_stop_pass();
        else s3_end_pass();
    } while (!restart && goes_on(0x4B80, LOOP));
    S3->looping = 0;
    return restart;
}

static void start_split_loop(void)
{
    u32 cheat = byte_at(0x4C1C, AT(0xFFD2)), speed = rb(SPLIT_PHASE);
    RUN(0x4C1C, 0x4C3C, !cheat ? 38u : speed != 0xA0 ? 66u : 110u) {
        ww(SPLIT_SPEED, 0);
        tested(cheat, BYTE);
        if (cheat) {
            setb(&D[0], speed);
            compared(speed, 0xA0, BYTE);
        }
        if (cheat && speed == 0xA0) {
            setw(&D[0], shift(1, 1, rw(AT(0xFF84)), 8, WORD));
            set_word(SPLIT_SPEED, D[0]);
        }
    }
    RUN(0x4C3C, 0x4C42, 16) set_word(AT(0xF626), 0x3F);
    call(0x4C42, 0x3306);
    clear_mode_flag(0x4C48, SPLIT_LOOP, 52);
}

/* An extra pass of the game in the same field, with the pads read again */
static void read_pads_again(void)
{
    call(0x4C82, 0x166E);
    device(0x4C86, 20, Z80_BUS, 2, 0x100);
    call(0x4C8E, 0x1372);
    device(0x4C92, 20, Z80_BUS, 2, 0);
    RUN(0x4C9A, 0x4CAC, 48) {
        ww(AT(0xFB00), 0);
        set_long(AT(0xFBFC), AT(0xFB00));
        A[5] = AT(0xAC00);
    }
    RUN(0x4CAC, 0x4CBC, 8*44 - 2) {
        for (; A[5] < AT(0xB000); A[5] += 0x80) ww(A[5], 0);
        compared(A[5], AT(0xB000), LONG);
    }
}

static int run_split_level(void)
{
    do {
        wait_for_field(SPLIT_LOOP);
        push(0x4C72, 12, 2);
        ww(A[7], 4);
        tested(4, WORD);
        RUN(0x4C76, 0x4CBC, 10) {}
        for (u32 again = 1, left;;) {
            if (again) {
                call(0x4CBC, 0x5874);
                call(0x4CC0, 0x1919E);
                call(0x4CC6, 0x1A478);
            }
            left = low(word_at(0x4CCC, A[7]) - 1);
            RUN(0x4CCC, left ? 0x4C78u : 0x4CD0u, left ? 22u : 20u) ww(A[7], alu_sub(1, rw(A[7]), WORD, 0, 0));
            if (!left) break;
            again = word_at(0x4C78, SPLIT_PHASE) + rw(SPLIT_SPEED) > 0xFFFF;
            RUN(0x4C78, again ? 0x4C82u : 0x4CCCu, again ? 36u : 38u) {
                setw(&D[0], rw(SPLIT_SPEED));
                ww(SPLIT_PHASE, alu_add(low(D[0]), rw(SPLIT_PHASE), WORD, 0, 0));
            }
            if (again) read_pads_again();
        }
        pop(0x4CD0, 8, 2);
        if (restarts(0x4CD2)) return 1;
        call(0x4CDA, 0x392CC);
        call(0x4CE0, 0x26A92);
        call(0x4CE6, 0x1938E);
        call(0x4CEC, 0x332A);
        call(0x4CF2, 0x1A0A);
        call(0x4CF6, 0x1DB2);
    } while (goes_on(0x4CFC, SPLIT_LOOP));
    return 0;
}

void GameModeLevel(void)
{
    u32 waited = m68k.pc == WAITED, two = m68k.pc == SPLIT_LOOP, looping = m68k.pc != RESTART, again;
    do {
        if (!looping) {
            set_up_level();
            two = word_at(0x4AC6, TWO_PLAYER);
            RUN(0x4AC6, two ? 0x4C1Cu : 0x4ACEu, two ? 22u : 24u) tested(two, WORD);
            if (two) start_split_loop();
            else start_loop();
        }
        looping = 0;
        if (two) again = run_split_level();
        else if (gen_sim_hz() != gen_native_hz()) again = run_fast_level(waited);
        else again = run_level(waited);
        waited = 0;
    } while (again);
}
