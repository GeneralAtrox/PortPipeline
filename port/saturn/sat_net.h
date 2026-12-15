/* Saturn netplay v2. One active-high two-byte digital pad per seat.
 * A session owns its tick counter independently of the guest VBlank. */
#ifndef SAT_NET_H
#define SAT_NET_H
#include "sat.h"
struct SaveStateOut;
struct SaveStateIn;
int sat_net_silent(void);
int sat_net_remote(void);
int sat_net_players(void);
void sat_net_default_players(int n);
void sat_net_set_players(int n); /* a room of n seats (2..SAT_MAX_SEATS); the boot manifest stays frozen */
const u8 *sat_net_level(u32 *bytes);
void sat_net_checkpoint(void);
void sat_net_request(void);
void sat_net_backup_reset(void);
void sat_net_backup_save(struct SaveStateOut *out);
int sat_net_backup_load(const struct SaveStateIn *in);
int sat_net_apply(const struct SaveStateIn *in);


int sat_net_option(const char *arg, const char *value); /* the arguments taken, 0 if not ours */
void sat_net_start(const u8 *image, u32 size); /* digest the immutable image before boot */
void sat_net_started(void);            /* freeze the room manifest after registry startup */
int sat_net_on(void);
void sat_net_vblank(void);             /* sat_sys.c, --det: before each vertical blank, the frame's pads */
u32 sat_net_pads_n(u32 *data, unsigned max_seats); /* up to SAT_MAX_SEATS pads */
u32 sat_net_pads(u32 data[4]);         /* sat_input.c: this frame's pads, as sat_pad_data gives them */
void sat_net_end(void);                /* port_exit: the summary, then the link closes */
u32 sat_pad_word(const HostPad *pad);  /* sat_input.c: the Saturn buttons held (1 = pressed) */
long long sat_net_next(void);         /* when the next vertical blank is due (QueryPerformanceCounter): the last one's + a period */

#ifdef SAT_NET_INTERNAL /* sat_net.c, sat_net_setup.c, sat_online.c and a game's own online screens */
#include "netplay.h"
void sat_net_accept_tick(void *ctx, uint32_t tick, const NpTick *t);
typedef struct SatNet {
    int on, host, pace, test_frame;
    u32 test_addr;
    int live, controller, players;
    u32 tick, stop;
    NpSession *s;
} SatNet;
extern SatNet sat_net;
void sat_net_rollback(NpRollbackOps *ops);
void sat_net_record(const NpTick *tick);
void sat_net_reset(void);
void sat_net_frame(void);
int sat_net_poll(void);
void sat_net_game(NpGame *g);                                     /* sat_net.c: the adapter */
void sat_net_pace(void);                                          /* sat_net_setup.c */
void sat_net_idle(long long until);
void sat_net_plant(u32 f);
#define SAT_NET_NO_PAD 0xffffffffu
void sat_online_watch(u32 f, u32 pad); /* sat_online.c: each frame, this player's pad */
u32 sat_net_get32(const u8 *p);
void sat_net_put32(u8 *p, u32 v);
#endif
#endif
