/* Live Agent IPC (--agent-tools on, --agent-ipc PIPE): local agents play alongside the human at full speed.
 * Nearest existing: qa_step.h (--step-ipc) - it freezes the guest thread between steps on a headless fixed clock;
 * this one never blocks the game: a dedicated pipe thread serves \\.\pipe\pg_agent_<PID> and shares a mailbox with
 * the game thread under an SRWLOCK held for a memcpy (48 bytes of pads, or a buffer pointer swap for frames).
 *
 * Wire (little endian, one client): LiveAgentReq + payload[len] in, LiveAgentResp + payload[len] out.
 *   hello         arg 1 (| LIVE_HELLO_PEEK: read-only)  -> JSON {game, console, pid, max_pads, tick_hz, data_dir, log_path}
 *                 refused while an online match or a replay runs; a non-peek hello while STOPPED starts a session
 *   ping          payload: status detail (<= 48 B)       -> len 0; refreshes the 1.5 s heartbeat
 *   get_frame     arg: last frame id seen                -> u16 w, u16 h, u32 frame id, w*h RGB24 (len 0: unchanged)
 *   get_telemetry                                        -> JSON (<= 4 KiB): vblank, fps, game_hz, fields, counts, health
 *   set_pads      arg: seat mask 0x1..0xF, LivePad[4]    -> len 0; ignored unless ACTIVE; lease min(hold_vb, 90) blanks
 *   capture       arg 1 scene, 2 qasnap; payload reason  -> text: what was queued, "" while on cooldown
 *   detach                                               -> len 0; the session stops and every virtual seat is let go
 * Fail-safes: each seat's lease runs out by itself; no request for 1.5 s, a closed pipe, a replay or an online match
 * stops the session; a stopped session zeroes every virtual pad and disconnects the virtual seats at once. */
#ifndef PORT_LIVE_AGENT_IPC_H
#define PORT_LIVE_AGENT_IPC_H
#include "base.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct LivePad {
    u32 buttons;    /* HOST_PAD_* */
    u8 lt, rt;      /* triggers 0..255 */
    s8 lx, ly;      /* left stick, negative up */
    s8 rx, ry;      /* right stick */
    u16 hold_vb;    /* lease in vertical blanks, 1..90 */
} LivePad;
typedef struct LiveAgentReq {
    char verb[16];
    u32 arg, len;
} LiveAgentReq;
typedef struct LiveAgentResp {
    u32 len, vblank, state_flags;
} LiveAgentResp;

enum { LIVE_STOPPED, LIVE_ACTIVE, LIVE_PAUSED };
enum { LIVE_SEATS = 4, LIVE_LEASE_MAX = 90, LIVE_PAYLOAD_MAX = 4096, LIVE_HELLO_PEEK = 0x10000 };
enum {
    LIVE_F_ACTIVE = 1u << 0, LIVE_F_PAUSED = 1u << 1, LIVE_F_DIRECTOR = 1u << 2, LIVE_F_HUMAN_PAUSE = 1u << 3,
    LIVE_F_PLAYERS_SHIFT = 4, LIVE_F_HUMAN_TRIPPED = 1u << 8, LIVE_F_COOP_JOIN_OPEN = 1u << 9
};

int live_agent_option(const char *arg, const char *value); /* --agent-*: 2 if ours, else 0 */
int live_agent_tools(void);           /* --agent-tools on: the Tools menu, the pill and the hotkeys exist */
const char *live_agent_setting(const char *key); /* "preset", "url", "model", "game", "script": "" when not given */
int live_agent_hotkey(void);          /* --hotkey-agent-pause: the SDL scancode taken with Ctrl+Shift (default A) */

/* Control: any thread (the menu, the pill, the hotkey, the pipe). */
int live_agent_state(void);
u32 live_agent_flags(void);
const char *live_agent_blocked(void); /* why a session cannot start now (online match, replay), or NULL */
int live_agent_start(void);           /* opens the pipe; 0 when refused */
void live_agent_pause(int human);
void live_agent_resume(void);
void live_agent_stop(const char *why);
void live_agent_set_players(int n);
int live_agent_players(void);
void live_agent_set_director(int on);
void live_agent_set_human_pause(int on);
int live_agent_status(char *out, unsigned cap); /* the worker's last ping detail, "" if none */
const char *live_agent_pipe_name(void);
int live_agent_attached(void);
int live_agent_take_reap(void);       /* 1 once after a stop: the host ends the worker's job */

/* Game thread. */
u32 live_agent_pads(HostPad *pad, u32 n, s8 right[][2], int human); /* input.c, before session_pad: virtual seats */
void live_agent_poll(u32 frame);      /* scene_dump_poll, after frame_diag_poll: frame tap, telemetry, watchdog */

#ifdef __cplusplus
}
#endif
#endif
