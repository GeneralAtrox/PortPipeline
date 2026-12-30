/* What the players' routines share. */
#pragma once
#include "s3_piece.h"

/* The view goes back to its place after a look up or down. */
static inline void recenter_camera(void)
{
    enum { CENTER = 0x60 };
    u32 shift = gen_load(m68k.a[5], 2), step = (u32)share(2);
    compare(2, shift, CENTER);
    if (branches(12u, shift == CENTER, 8u)) return;
    if (!branches(0u, shift > CENTER, 8u)) {
        shift += 2u * step;
        gen_native_charge(12u);
    }
    gen_store(m68k.a[5], 2, difference(2, shift, step));
    gen_native_charge(12u);
}

/* A whole way that a speed of the console would go in a frame is due in this pass. The speed does a share of it. */
static inline void go_at_once(u32 position, s32 way)
{
    if (s3_shares) set_mine(position, 4, mine(position, 4) + (u32)(way - share(way)));
}

/* After a move by a speed that gravity then makes grow (s3_rate.h, fall_ahead) */
static inline void stay_with_fall(s32 gravity)
{
    if (s3_shares) set_mine(0x14, 4, mine(0x14, 4) - (u32)fall_ahead(gravity));
}

/* Top speed, acceleration and brakes of the player whose table a4 has */
static inline void set_speeds(u32 top_speed, u32 acceleration, u32 brakes)
{
    gen_store(m68k.a[4], 2, top_speed);
    gen_store(m68k.a[4] + 2u, 2, acceleration);
    gen_store(m68k.a[4] + 4u, 2, brakes);
    gen_native_charge(44u);
}

static inline void set_speeds_of_character(void)
{
    enum { SPEED_TABLE = 0x5E000, CHARACTER = 0x38 };
    u32 speeds = SPEED_TABLE + 8u * mine(CHARACTER, 1);
    m68k.d[0] = 8u * mine(CHARACTER, 1);
    set_speeds(gen_load(speeds, 2), gen_load(speeds + 2u, 2), test(2, gen_load(speeds + 4u, 2)));
    m68k.a[1] = speeds + 6u;
    m68k.sr &= (u16)~X;
    gen_native_charge(52u);
}

/* The cheat: B turns a player into the cursor that places objects. */
static inline u32 starts_debug(void)
{
    const u32 pressed = 0xFFFFF605u, is_allowed = 0xFFFFFFFAu, placement = 0xFFFFFE08u, locks_controls = 0xFFFFF7CAu;
    if (branches(12u, !test(2, gen_load(is_allowed, 2)), 8u)) return 0u;
    set_codes(Z, gen_load(pressed, 1) & 0x10u, 0u);
    if (branches(16u, !(gen_load(pressed, 1) & 0x10u), 8u)) return 0u;
    gen_store(placement, 2, 1u);
    gen_store(locks_controls, 1, test(1, 0u));
    gen_native_charge(48u);
    return 1u;
}

/* Tails lets go of Sonic, if he carries him. */
static inline void drop_sonic(void)
{
    const u32 is_carried = 0xFFFFF73Eu, sonic = 0xFFFFB000u, control = sonic + 0x2Eu, status = sonic + 0x2Au;
    test(2, 0u);
    if (branches(12u, !gen_load(is_carried, 1), 8u)) return;
    m68k.a[1] = sonic;
    gen_store(control, 1, 0u);
    gen_store(status, 1, gen_load(status, 1) | 2u);
    gen_store(is_carried, 2, 0u);
    gen_native_charge(60u);
}

/* A level without a top and bottom */
static inline void wrap_position(void)
{
    const u32 camera_top = 0xFFFFEE18u, height_mask = 0xFFFFEEAAu;
    if (branches(16u, gen_load(camera_top, 2) != 0xFF00u, 8u)) return;
    set_word(m68k.d[0], gen_load(height_mask, 2));
    set_mine(0x14, 2, mine(0x14, 2) & m68k.d[0]);
    gen_native_charge(28u);
}

/* A roll at speed 0 has ended, but not where the slope pulls harder than the roll's friction: the console adds both in
 * one step, and between two passes their shares may cancel out. */
static inline u32 is_pulled_on(u32 friction)
{
    enum { SINES = 0x1FEC, ANGLE_OF_GROUND = 0x26, ROLL_PULL = 0x50 };
    u32 angle = mine(ANGLE_OF_GROUND, 1);
    s32 pull = ((s16)gen_load(SINES + 2u * angle, 2) * ROLL_PULL) >> 8;
    if (!s3_shares || ((angle + 0x60u) & 0xFFu) >= 0xC0u) return 0u;
    return pull < 0 ? -(pull >> 2) > (s32)friction : pull > (s32)friction;
}
