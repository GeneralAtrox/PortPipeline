#pragma once
#include "netplay.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Register before the menu is built. Call poll on each game-thread safe
 * point, including offline. NP_WAIT holds guest time during the handshake.
 * Start at np_first_tick(*session) on connection. The UI owns this session.
 * NULL game unregisters and leaves. Controller is the local seat.c index. */
void np_live_register(const NpGame *game, const NpConfig *defaults);
int np_live_poll(NpSession **session, int *controller);
int np_live_available(void);
/* For a game's own online screen: the same session, driven without the panel. While it is, np_live_poll never
 * returns NP_WAIT (the game runs on while joining) and nothing opens; a failure is kept for np_live_error.
 * The next np_live_poll acts. Choosing Host or Join in the panel takes the session back. */
void np_live_host(int internet, int delay, const void *setup, uint32_t setup_len); /* setup: at most NP_MAX_SETUP (64 KiB) */
void np_live_join(const char *target); /* room code or IP:port */
void np_live_leave(void);
NpSession *np_live_session(void);    /* NULL without one; still connecting counts */
const char *np_live_error(void);     /* "" while there is none */
/* The game's seats or add-ons changed: what the next room is opened with. */
void np_live_refresh(const NpGame *game, const NpConfig *config);
/* Queue the shared panel on the window thread. Safe from a native menu
 * input callback. Live rooms reopen on their status page. */
void host_open_online(void);
void np_ui_title(const char *game_name); /* kit-provided, valid for the run */
void np_ui_request(int join);
void np_ui_capture(const char *path);
void np_ui_capture_frame(void);
int np_ui_menu_shot(void);
int np_ui_wanted(void);
int np_ui_draw(int screenshot);
void np_ui_done(void);
int np_ui_playing(void);
int np_ui_connecting(void);
void np_ui_status(void *window);
int np_ui_event(const void *event);
void np_ui_present(void);
void np_ui_shutdown(void);
void np_ui_modal(const char *shot);
void np_ui_run(void *window, void (*event)(const void *), const char *shot);
/* A title's own menu screens can run a room in place of the shared panel, which then never opens. A held room
 * answers joiners while the game plays on offline: np_live_poll keeps returning no session until the host starts
 * (np_native_start) or the host's setup reaches a guest, then hands it over like the panel's. Game thread only. */
enum { NP_NATIVE_OFF, NP_NATIVE_HOSTING, NP_NATIVE_JOINING, NP_NATIVE_STARTING, NP_NATIVE_LIVE };
typedef struct NpNativeStatus {
    int phase, seat, linked, reach; /* seat -1 unknown; linked: a guest's host answers; reach: np_join_code's */
    uint32_t seats, rtt_ms;         /* seats: a bit per taken seat, bit 0 the host; a waiting guest's as its host last told it */
    char code[96], address[48];     /* this copy's room code, and a host's LAN ip:port */
    char notice[180];               /* why the last room failed or ended; cleared by the next host, join or leave */
} NpNativeStatus;
/* 1: the room is held. controller: the local seat.c pad that plays. */
int np_native_host(int port, int delay, int internet, int controller);
int np_native_join(const char *address_or_code, int port, int controller);
int np_native_hold(void);    /* np_live_poll's pump: 1 while a room is still held */
int np_native_holding(void);
void np_native_start(void);  /* host: the match starts for everyone in the room */
void np_native_leave(void);  /* drops a held room and clears the notice */
int np_native_punch(const char *guest_code); /* host: reach a guest through their return code */
void np_native_status(NpNativeStatus *out);
void np_native_rtts(uint32_t ms[NP_MAX_PLAYERS]); /* held room, zero for unmeasured seats */
/* netplay_ui.cpp's side of the handover */
NpSession *np_ui_start(const char *join_to, int port, int delay, int internet);
void np_ui_adopt(NpSession *session, int controller);
void np_native_fail(const char *why);
const NpConfig *np_ui_config(void); /* the registered digests, for a title's own room list */
#ifdef __cplusplus
}
#endif
