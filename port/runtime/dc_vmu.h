#ifndef DC_VMU_H
#define DC_VMU_H
#include "base.h"
#ifdef GAME_H
#include "dc_rewind_region.h"
#endif
void dc_vmu_profile(void);
/* A game with private hands can request one card per controller. */
extern const int dc_private_vmus;
int dc_vmu_read(const char *name, void *data, u32 size);
int dc_vmu_write(const char *name, const void *data, u32 size);
/* A card image that follows online play: blank while online, the player's own offline (dc_vmu.c). */
int dc_vmu_follow(u32 socket, u8 *image, int *online, const char *tag);
#endif
