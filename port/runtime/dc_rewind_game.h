/* State of a game's own that goes back with a rewind only while the game wants it to. dc_rewind_region.h puts a unit's
 * statics in every snapshot of every run; a game with large tables behind an option gives them here instead. */
#ifndef DC_REWIND_GAME_H
#define DC_REWIND_GAME_H
#include "port.h"

enum { DC_GAME_REGIONS = 32 };

/* Region i (below DC_GAME_REGIONS): its address and size, or NULL when it takes no part now. Asked at each snapshot, on
 * the game's thread. A region keeps its address and size for the whole run. Loading a snapshot writes back the regions it
 * was taken with and leaves the others alone: the game's on_reset (dc_native_c.py) runs next and settles those. */
u8 *dc_game_region(u32 i, u32 *bytes);

#endif
