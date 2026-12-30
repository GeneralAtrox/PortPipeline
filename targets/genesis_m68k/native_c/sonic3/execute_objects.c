/* Run_Objects: every used slot's routine; while the player dies only the first and last ones, and the rest are drawn. */
#include "s3_piece.h"

#define DRAW_SPRITE 0x00019240u
#define OBJECTS 0xFFFFB000u
#define PLAYER_ROUTINE 0xFFFFB005u
#define OBJECTS_ARE_FROZEN 0xFFFFF623u
#define TWO_PLAYERS 0xFFFFFFD8u

enum { OBJECT_SIZE = 0x4A, RENDER_FLAGS = 4, WAS_ON_SCREEN = 0x80, DYING = 6, DROWNING = 12 };
enum { ALL_SLOTS = 110, PLAYER_SLOTS = 4, LEVEL_SLOTS = 90, EFFECT_SLOTS = 16 };

static u32 next_routine(void)
{
    m68k.d[0] = test(4, mine(0u, 4));
    return branches(12u, m68k.d[0] == 0u, 8u) ? 0u : m68k.d[0];
}

static u32 has_next_slot(void)
{
    m68k.a[0] += OBJECT_SIZE;
    gen_native_charge(8u);
    return counts_down(&m68k.d[7]);
}

static void run_objects(u32 slots)
{
    m68k.d[7] = slots - 1u;
    gen_native_charge(4u);
    do {
        u32 routine = next_routine();
        if (!routine) continue;
        m68k.a[1] = routine;
        gen_native_charge(4u);
        call(0x191C6u, routine);
    } while (has_next_slot());
    gen_native_charge(16u);
}

static void draw_objects(u32 slots)
{
    m68k.d[7] = slots - 1u;
    do {
        if (next_routine() && !branches(12u, !(test(1, mine(RENDER_FLAGS, 1)) & WAS_ON_SCREEN), 8u))
            call(0x191E8u, DRAW_SPRITE);
    } while (has_next_slot());
    gen_native_charge(16u);
}

static u32 is_level_running(void)
{
    if (branches(12u, gen_load(TWO_PLAYERS, 2), 8u)) return 1u;
    if (branches(16u, gen_load(PLAYER_ROUTINE, 1) == DROWNING, 8u)) return 1u;
    return !branches(16u, gen_load(PLAYER_ROUTINE, 1) >= DYING, 8u);
}

void ExecuteObjects(void)
{
    if (s3_pass) {
        s3_run_objects();
        return;
    }
    if (branches(12u, test(1, gen_load(OBJECTS_ARE_FROZEN, 1)), 8u)) {
        gen_native_charge(16u);
        return;
    }
    m68k.a[0] = OBJECTS;
    gen_native_charge(8u);
    if (is_level_running()) {
        run_objects(ALL_SLOTS);
        return;
    }
    gen_native_charge(18u);
    enter(0x191D6u);
    run_objects(PLAYER_SLOTS);
    gen_store(m68k.a[7], 4, 0x191DAu);
    gen_native_charge(22u);
    draw_objects(LEVEL_SLOTS);
    leave();
    gen_native_charge(10u);
    run_objects(EFFECT_SLOTS);
}
