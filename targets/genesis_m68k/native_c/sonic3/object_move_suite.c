/* ObjectMoveAndFall and ObjectMove: an object goes along its speed, and gravity pulls the first kind.
 * In a pass at a higher rate a player goes its share. Any other object moves in the pass that ends a tick, and is noted
 * as one that its speed moves on (s3_objects.c). */
#include "s3_piece.h"

enum { ENTRY_WITH_GRAVITY = 0x191F6, OBJECTS = 0xB000, UNDER_WATER = 0x40 };
enum { X_POSITION = 0x10, Y_POSITION = 0x14, X_SPEED = 0x18, Y_SPEED = 0x1A, STATUS = 0x2A };
enum { GRAVITY = 0x38, GRAVITY_IN_WATER = 0x10 };

static void move_along(u32 position_field, u32 speed, u32 ahead)
{
    u32 step = (u32)share((s32)(s16)speed * 256) - ahead;
    m68k.d[0] = step;
    set_mine(position_field, 4, sum(4, mine(position_field, 4), step));
}

static void note_mover(void)
{
    u32 place = (m68k.a[0] & 0xFFFFu) - OBJECTS;
    if (place < S3_SLOTS * S3_SLOT_SIZE && place % S3_SLOT_SIZE == 0u) S3->moves[place / S3_SLOT_SIZE] = S3_BY_SPEED;
}

void ObjectMove_Suite(void)
{
    u32 y_speed, ahead = 0u;
    if (s3_pass && !s3_shares) note_mover();
    move_along(X_POSITION, mine(X_SPEED, 2), 0u);
    y_speed = mine(Y_SPEED, 2);
    if (m68k.pc == ENTRY_WITH_GRAVITY) {
        ahead = (u32)fall_ahead(mine(STATUS, 1) & UNDER_WATER ? GRAVITY_IN_WATER : GRAVITY);
        set_mine(Y_SPEED, 2, y_speed + (u32)share(GRAVITY));
        gen_native_charge(20u);
    }
    move_along(Y_POSITION, y_speed, ahead);
    gen_native_charge(144u);
}
