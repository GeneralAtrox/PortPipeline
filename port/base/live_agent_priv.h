/* The mailbox live_agent_ipc.c (pipe thread) and live_agent_tap.c (game thread) share. Everything here is read and
 * written under g_live.lock, held only for small copies and pointer swaps. */
#ifndef PORT_LIVE_AGENT_PRIV_H
#define PORT_LIVE_AGENT_PRIV_H
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "live_agent_ipc.h"

enum { LIVE_TELE_MAX = 4096, LIVE_FRAME_PIXELS = 320 * 180, LIVE_CONNECT_MS = 20000, LIVE_HEARTBEAT_MS = 1500,
       LIVE_RESUME_QUIET_VB = 20 };

typedef struct LiveBox {
    SRWLOCK lock;
    int state, tripped, players, director, human_pause, attached, peek, coop_open, reap;
    LivePad pads[LIVE_SEATS];
    u32 expiry[LIVE_SEATS];
    u32 vblank, resume_vb;     /* the game thread's last vertical blank; when the session last resumed */
    int armed;                 /* a human trip may fire: no human input was seen since the resume */
    u64 seen_ms, start_ms;     /* the client's last request; the session's start */
    char detail[49];
    const char *blocked;       /* the game thread's last answer to live_agent_blocked */
    u32 *frame_front;          /* the newest published 320x180 RGBA thumbnail (the game thread's back is its own) */
    u32 frame_id, frame_w, frame_h;
    int frame_fresh, want_frame, want_tele;
    char tele[LIVE_TELE_MAX + 1];
    u32 tele_n;
    int capture;               /* 1 scene, 2 qasnap: queued for the game thread */
    char capture_reason[121];
    HANDLE wake;               /* set by the game thread when it publishes a frame or the telemetry */
    char hello[1024];          /* the hello JSON, made on the game thread at start */
    char note[160];            /* a line the pipe thread leaves for the game thread to log */
} LiveBox;
extern LiveBox g_live;

u64 live_now_ms(void);
void live_release_locked(const char *why); /* lock held: STOPPED, every lease cleared, the host reaps the worker */
u32 live_flags_locked(void);
int live_pipe_open(void);                  /* live_agent_ipc.c: the pipe and its thread, once */
u32 *live_swap_frame(u32 *mine, u32 *id);  /* pipe thread: takes the newest frame, gives back its old buffer */
void live_log(const char *fmt, ...);       /* game or window thread: the game log and the port log */
void live_note_locked(const char *line);   /* pipe thread, lock held: logged at the next poll */
#endif
