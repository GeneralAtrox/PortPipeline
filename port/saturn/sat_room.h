/* sat_room.c: the room behind a title's own ONLINE screen. One public list (the Phangrade lobby and LAN), HOST ROOM at
 * the session's full size, and the host may start with whoever is in. No codes, passwords or addresses reach the screen.
 * The title draws; this keeps the room. Game thread only. */
#ifndef SAT_ROOM_H
#define SAT_ROOM_H
#include "sat.h"

enum { SR_IDLE, SR_HOSTING, SR_JOINING, SR_STARTING };
enum { SAT_ROOMS = 32 };

typedef struct SatRoomView {
    int phase, used, max, rooms; /* used/max: seats taken and offered in this copy's room */
    char host[34];               /* "BLC-4F9C" while this copy hosts */
    char notice[64];             /* why the last room failed or ended (capitals), or "" */
    struct { char name[34]; int used, max; } room[SAT_ROOMS]; /* open rooms; max 0: not known */
} SatRoomView;

int sat_room_open(const char *game_id, const char *tag, int delay); /* 0: online play is not available */
void sat_room_host(void);
void sat_room_join(int index); /* index into the view's rooms */
const SatRoomView *sat_room_tick(void); /* once a frame while the screen is up */
int sat_room_start(void);  /* the host, with others in: the room starts (1); alone (0): the caller plays offline */
void sat_room_close(void); /* leaves the room and the lists */

#endif
