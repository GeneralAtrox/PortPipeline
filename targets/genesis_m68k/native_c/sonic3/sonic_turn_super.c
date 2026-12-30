/* Fifty rings and all emeralds: Sonic turns super. */
#include "s3_piece.h"

#define PALETTE_TIMER 0xFFFFF65Eu
#define PALETTE_STATE 0xFFFFF65Fu
#define SUPER_FRAMES 0xFFFFF670u
#define IS_SUPER 0xFFFFFE19u
#define SUPER_STARS 0xFFFFCBC0u
#define SUPER_STARS_CODE 0x00017EA2u
#define SUPER_SPRITES 0x00141194u

enum { PLAY_SOUND = 0x00160A, PLAY_MUSIC = 0x0015E2, SUPER_SOUND = 0xFF9F, SUPER_MUSIC = 0x2C };
enum { SPRITES = 0xC, ANIMATION = 0x20, POWERS = 0x2B, CONTROL = 0x2E, INVINCIBILITY = 0x35 };
enum { IS_INVINCIBLE = 2, TRANSFORMS = 0x1F, STANDS_STILL = 0x81, FRAMES_PER_RING = 60 };

static void set_paces(u32 top_speed, u32 acceleration, u32 brakes)
{
    gen_store(m68k.a[4], 2, top_speed);
    gen_store(m68k.a[4] + 2u, 2, acceleration);
    gen_store(m68k.a[4] + 4u, 2, brakes);
}

void Sonic_TurnSuper(void)
{
    gen_store(PALETTE_STATE, 1, 1u);
    gen_store(PALETTE_TIMER, 1, 15u);
    gen_store(IS_SUPER, 1, 1u);
    gen_store(SUPER_FRAMES, 2, FRAMES_PER_RING);
    set_mine(SPRITES, 4, SUPER_SPRITES);
    set_mine(CONTROL, 1, STANDS_STILL);
    set_mine(ANIMATION, 1, TRANSFORMS);
    gen_store(SUPER_STARS, 4, SUPER_STARS_CODE);
    set_paces(0xA00u, 0x30u, 0x100u);
    set_mine(INVINCIBILITY, 1, 0u);
    set_mine(POWERS, 1, mine(POWERS, 1) | IS_INVINCIBLE);
    set_word(m68k.d[0], test(2, SUPER_SOUND));
    gen_native_charge(232u);
    call(0x12A76u, PLAY_SOUND);
    set_word(m68k.d[0], test(2, SUPER_MUSIC));
    m68k.pc = PLAY_MUSIC;
    gen_native_charge(20u);
}
