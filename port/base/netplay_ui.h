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
#ifdef __cplusplus
}
#endif
