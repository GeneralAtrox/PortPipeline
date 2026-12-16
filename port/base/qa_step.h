/* Persistent --step-ipc \\.\pipe\pg_step_ID. Headless, fixed clock, record on,
 * tick presentation only. Refused unless the console sets PORT_CONSOLE_STEP_SAFE
 * (its presented frame is a state safe point).
 * Keep the guest thread stopped between commands. One client, little endian.
 *
 * Request: zero-padded verb[16], u32 frames, u32 payload bytes, HostPad,
 * then payload. For step and read_ram this is up to 64 (address,size) u32
 * pairs (64 KiB total). load takes a UTF-8 state path at the first freeze.
 * checkpoint and backtrack use one in-memory slot. emit takes a UTF-8 output
 * stem, writes .ptrec and .state, then the client closes the connection. It needs --record on.
 * Reply: u32 length (0xffffffff on refusal), u32 current vblank, payload.
 * frames counts vertical blanks: the reply comes at the first presented frame at or past the step's last blank
 * (a lite console's, at that blank itself). advance is step without the picture. RAM bytes are in guest order, read a byte
 * at a time, followed on step by 320x240 top-down RGB8.
 * step2 / advance2 keep the 32-byte header and prefix the payload with P1's signed rx,ry (negative up).
 * pads2 carries packed 10-byte records (HostPad then rx,ry). Original verbs give a centred right stick.
 * Dreamcast steps start before input at blank V and cover [V,V+frames), including every poll within a blank.
 * pads sets players 2.. (payload: HostPad each, up to 7, none clears) for the steps after it; player 1 is the
 * request's HostPad. shot writes the full-resolution 24-bit BMP to the UTF-8 path payload. shot_rgb replies with the
 * picture itself, top-down RGB8, frames being width << 16 | height (0: 640x480, the most): no file is written where the
 * kit has console_capture_rgb.
 * --headless-skip-draw 1: the kit leaves out the host drawing of blanks well before a step's end (qa_step_skip_draw);
 * the game runs the same, only unseen pictures are not made.
 * A console with PORT_CONSOLE_STATE_REPLAY (the Dreamcast: its state is a replay from boot) or PORT_CONSOLE_STEP_LITE runs "lite": step,
 * advance, read_ram, pads, shot, shot_rgb and emit (the .ptrec only), with no --record needed to step; load,
 * checkpoint and backtrack are refused.
 */
#ifndef PORT_QA_STEP_H
#define PORT_QA_STEP_H
#include "base.h"

int qa_step_option(const char *arg, const char *value);
u32 qa_step_pads(HostPad *pad, u32 n, s8 right[][2]); /* before session_pad: the pads of a step; the connected bits of players 2.. */
void qa_step_poll(void);       /* once after each presented guest frame */
void qa_step_vblank(void);     /* each blank, serialized with presentation: a lite step may end here without a frame */
int qa_step_skip_draw(void);   /* --headless-skip-draw: 1 while a blank's picture will never be read (leave out host drawing) */
#endif
