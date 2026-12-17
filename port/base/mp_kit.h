/* mp_kit: the multiplayer rules every title shares, on top of netplay.h. Three parts: a held room's pick exchange
 * before lockstep starts, one gate for the replicated pads on menus, and persistent saves written only from ticks
 * that can no longer be rolled back.
 *
 * Nearest existing: netplay.h carries the room, the inputs and the setup blob but knows nothing of picks, menus or
 * saves; Vigilante8's port/src/online_room.inc does the pick exchange for that one game; coop_join.c is couch only. */
#ifndef PORT_MP_KIT_H
#define PORT_MP_KIT_H
#include "base.h"    /* u8, u32, HostPad */
#include "netplay.h" /* NpSession, NpConfig, NP_MAX_SETUP */
#ifdef __cplusplus
extern "C" {
#endif

#define NP_CHAN_SAVE 0xE4u /* reserved: the reliable save/checkpoint broadcast of a Mode B (np_chan) title */
#define MP_PICK_MAX 512u   /* the largest pick_bytes */

/* ---- 1. the held room before lockstep ----
 * Each copy picks (a car, a robot, its unlock mask) from its own save while the room is held; the host builds the one
 * setup blob from all the picks and np_set_setup's it.
 *  1. Set NpConfig.open = mp_pre_open in the config the room is opened with (UDP; other sessions pass straight
 *     through it).
 *  2. Hold the session yourself: np_ui_start, then np_mark_live(NULL), then mp_pre_attach. np_native_host/start
 *     cannot be used: they hold the session privately and set an empty setup.
 *  3. Each frame: np_service; a guest np_join (a long give-up) and mp_pre_submit_local; the host, on its START,
 *     mp_pre_host_commit until it returns 1.
 *  4. Then (host after 1, guest after np_join's NP_GO): np_mark_live(s), np_ui_adopt(s, pad). A portable session must
 *     be adopted at once, with no np_service between the commit and its first tick. */
typedef struct MpPreOps {
    u32 pick_bytes; /* 1..MP_PICK_MAX, the same on every copy */
    void (*build_local_pick)(u8 *out_pick, void *user); /* game thread; fill pick_bytes from the local save */
    /* host: picks holds NP_MAX_PLAYERS records of pick_bytes, record p seat p's, zeros where present_mask has no bit.
     * The picks come from the network: check them. Returns the blob's length (1..max_setup), 0 to refuse. */
    u32 (*assemble_setup)(const u8 *picks, u32 present_mask, u8 *out_setup, u32 max_setup, void *user);
} MpPreOps;

int mp_pre_open(NpTransport *t, const NpConfig *c, const uint8_t digest[NET_DIGEST], NpOnMessage on_msg,
                NpOnPeer on_peer, void *ctx, void (*log)(void *, const char *), void *log_ctx);
void mp_pre_attach(NpSession *s, const MpPreOps *ops, void *user); /* ops is copied */
/* 1: the host has (or will reliably get) this copy's pick; 0: the link is not up yet, call again; -1: no pick
 * exchange on s, or the setup has already come. Call again whenever the pick may have changed. */
int mp_pre_submit_local(NpSession *s);
/* 1: the setup is set; 0: a seated player's pick has not come yet; -1: not a host with an exchange, already
 * committed, the room ended, or assemble_setup refused. */
int mp_pre_host_commit(NpSession *s);

/* ---- 2. pad and menu gating ----
 * Run on the replicated pads (NpTick's, by seat) after np_tick, on every copy alike, before the game reads them. */
typedef enum MpGatePhase {
    MP_PHASE_WATCH_HOST = 0, /* seats 1.. are zeroed; the host drives menus and options */
    MP_PHASE_PRIVATE_SELECT, /* every present seat moves its own cursor and counts as joined; a guest's B is cleared */
    MP_PHASE_COUCH_DROPIN,   /* joined seats play; an unjoined one passes START only, which joins it */
    MP_PHASE_ACTIVE_PLAY     /* joined seats play, the rest are zeroed */
} MpGatePhase;
/* pads[p] is seat p's; present_mask is NpTick.present (the host's bit is taken as set). *joined_mask is updated and
 * must live where a rollback restores it (guest memory or the SaveStateProvider's blocks); NULL: every present seat
 * is joined. A seat that leaves loses its bit. */
void mp_menu_gate_pads(HostPad *pads, u32 max_pads, u32 present_mask, u32 *joined_mask, MpGatePhase phase);

/* ---- 3. saves ---- */
typedef struct MpSavePolicy {
    const char *game_id; /* for the log */
    int (*apply_seed)(const u8 *seed, u32 len, void *user); /* session memory or net disk, before tick 1; 1 ok */
    /* this copy's REAL save, never the session's net disk; 1 written, 0 try again */
    int (*write_persistent)(const u8 *data, u32 len, int is_shared_coop_slot, void *user);
    /* a co-op save loaded for one player: drop players 2.., their entities and bindings, and restore 1P difficulty,
     * in place. *inout_len may stay or shrink. Must be harmless on a save that never was co-op. 1 ok, 0 failed with
     * the buffer unchanged. */
    int (*sanitize_solo)(u8 *save_buf, u32 *inout_len, void *user);
} MpSavePolicy;

enum { MP_SAVE_REFUSED = -1, MP_SAVE_LATER = 0, MP_SAVE_COMMITTED = 1 };

/* The policy is copied; NULL unregisters. Register again for each room: it forgets the last receipt. */
void mp_save_register(const MpSavePolicy *policy, void *user);
int mp_save_seed(const u8 *seed, u32 len); /* apply_seed; also forgets the last receipt. 1 ok, 0 not applied */
/* The newest tick no rollback can change (a Mode B session never rolls back: UINT32_MAX). */
uint32_t np_confirmed_tick(const NpSession *s);
/* One reward, unlock or checkpoint of the running session. tick: the tick that earned it (not the current one);
 * receipt_seq: 1, 2, 3... in the order earned, offered in that order.
 *   MP_SAVE_COMMITTED  written
 *   MP_SAVE_LATER      not yet (predicted tick, silent replay, or the write failed): OFFER IT AGAIN on a later tick.
 *                      A predicted tick is usually never replayed, so a single offer would be lost; keep the receipt
 *                      in guest state, which a rollback corrects.
 *   MP_SAVE_REFUSED    never: already written, from before this copy joined, no session or no policy */
int mp_save_commit_confirmed(u32 tick, u32 receipt_seq, const u8 *payload, u32 len, int is_shared_coop_slot);
/* sanitize_solo now. 1 sanitised, 0 no hook, -1 the hook failed. */
int mp_save_solo_sanitize(u8 *save_buf, u32 *inout_len);
/* Call on every load of the persistent save: sanitises when there is no session and fewer than 2 couch players,
 * else leaves the buffer alone (0). */
int mp_save_on_load(u8 *save_buf, u32 *inout_len);

#ifdef __cplusplus
}
#endif
#endif
