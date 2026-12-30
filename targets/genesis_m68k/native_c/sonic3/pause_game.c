/* Pause_Game: Start halts the level until it is pressed again. The cheat steps a frame or leaves for the level select,
 * and B leaves a competition. */
#include "s3_guest.h"

enum { BUTTON_B = 0x10, BUTTON_C = 0x20, BUTTON_A = 0x40, BUTTON_START = 0x80 };
enum { WAIT_FOR_VINT = 0x1FA2, SOUND_PAUSE = 0xA01C10, PAUSE_SOUND = 1, RESUME_SOUND = 0x80 };
#define HELD AT(0xF604)
#define PRESSED AT(0xF605)
#define PRESSED_2 AT(0xF607)
#define PAUSED AT(0xF63A)

/* TST or CMPI, BTST on a byte and the branch after it */
static u32 branch_on_bit(u32 pc, u32 a, u32 mask, u32 to, u32 if_set)
{
    u32 set = byte_at(pc, a) & mask;
    u32 taken = !set == !if_set;
    RUN(pc, taken ? to : pc + 8, taken ? 26u : 24u) bit_tested(set);
    return taken;
}

static u32 start_pressed(u32 pc, u32 if_pressed, u32 otherwise, u32 clocks)
{
    u32 one = byte_at(pc, PRESSED);
    RUN(pc, pc + 4, 12) {
        setb(&D[0], one);
        tested(one, BYTE);
    }
    u32 two = (one | byte_at(pc + 4, PRESSED_2)) & BUTTON_START;
    RUN(pc + 4, two ? if_pressed : otherwise, two ? 20u + clocks : 30u) {
        setb(&D[0], two);
        tested(two, BYTE);
    }
    return two;
}

static void tell_sound(u32 pc, u32 command)
{
    device(pc, 20, Z80_BUS, 2, 0x100);
    wait_for_z80(pc + 8);
    device(pc + 18, 20, SOUND_PAUSE, 1, command);
    device(pc + 26, 20, Z80_BUS, 2, 0);
}

static void set_paused(u32 pc, u32 is_paused)
{
    RUN(pc, pc + 6, 16) {
        ww(PAUSED, is_paused);
        tested(is_paused, WORD);
    }
}

static void leave_level(u32 pc, u32 clocks, u32 mode)
{
    RUN(pc, 0x171C, clocks) {
        wb(GAME_MODE, mode);
        tested(mode, BYTE);
    }
}

/* B leaves a competition of two players. */
static u32 leaves_competition(void)
{
    u32 zone = byte_at(0x16E8, ZONE_ACT), below = zone < 0xE, above = zone > 0x12;
    RUN(0x16E8, below ? 0x170E : 0x16F0, below ? 26u : 24u) compared(zone, 0xE, BYTE);
    if (below) return 0;
    RUN(0x16F0, above ? 0x170E : 0x16F8, above ? 26u : 24u) compared(zone, 0x12, BYTE);
    if (above) return 0;
    u32 mode = byte_at(0x16F8, AT(0xFF8B)), alone = !(mode & 0x80);
    RUN(0x16F8, alone ? 0x170E : 0x16FE, alone ? 22u : 20u) tested(mode, BYTE);
    if (alone || branch_on_bit(0x16FE, PRESSED, BUTTON_B, 0x170E, 0)) return 0;
    leave_level(0x1706, 26, 0xC0);
    return 1;
}

/* One frame of the pause: 0 while it lasts, 1 when it ends, 2 to step a frame */
static u32 paused_frame(void)
{
    RUN(0x16B6, 0x16BC, 16) {
        wb(VINT_ROUTINE, 0x10);
        tested(0x10, BYTE);
    }
    call(0x16BC, WAIT_FOR_VINT);
    u32 cheat = byte_at(0x16C0, AT(0xFFD1));
    RUN(0x16C0, cheat ? 0x16C6 : 0x16E8, cheat ? 20u : 22u) tested(cheat, BYTE);
    if (cheat) {
        if (!branch_on_bit(0x16C6, PRESSED, BUTTON_A, 0x16D8, 0)) {
            leave_level(0x16CE, 30, 0x28);
            return 1;
        }
        if (branch_on_bit(0x16D8, HELD, BUTTON_B, 0x1746, 1)) return 2;
        if (branch_on_bit(0x16E0, PRESSED, BUTTON_C, 0x1746, 1)) return 2;
    }
    if (leaves_competition()) return 1;
    return start_pressed(0x170E, 0x171C, 0x16B6, 8) != 0;
}

void Pause_Game(void)
{
    u32 lives = byte_at(0x166E, AT(0xFE12)), choice = 0;
    RUN(0x166E, lives ? 0x1678 : 0x173E, lives ? 28u : 26u) tested(lives, BYTE);
    if (!lives) {
        set_paused(0x173E, 0);
        rts(0x1744);
        return;
    }
    u32 was = word_at(0x1678, PAUSED);
    RUN(0x1678, was ? 0x168E : 0x167E, was ? 22u : 20u) tested(was, WORD);
    if (!was && !start_pressed(0x167E, 0x168E, 0x1744, 12)) {
        rts(0x1744);
        return;
    }
    set_paused(0x168E, 1);
    tell_sound(0x1694, PAUSE_SOUND);
    while (!choice) choice = paused_frame();
    if (choice == 2) {
        set_paused(0x1746, 1);
        tell_sound(0x174C, RESUME_SOUND);
        rts(0x176E);
        return;
    }
    tell_sound(0x171C, RESUME_SOUND);
    set_paused(0x173E, 0);
    rts(0x1744);
}
