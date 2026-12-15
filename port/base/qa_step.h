/* Persistent --step-ipc \\.\pipe\pg_step_ID. Headless, fixed clock, record on,
 * tick presentation only. Refused unless the console sets PORT_CONSOLE_STEP_SAFE
 * (its presented frame is a state safe point).
 * Keep the guest thread stopped between commands. One client, little endian.
 *
 * Request: zero-padded verb[16], u32 frames, u32 payload bytes, HostPad,
 * then payload. For step and read_ram this is up to 64 (address,size) u32
 * pairs (64 KiB total). load takes a UTF-8 state path at the first freeze.
 * checkpoint and backtrack use one in-memory slot. emit takes a UTF-8 output
 * stem, writes .ptrec and .state, then the client closes the connection.
 * Reply: u32 length (0xffffffff on refusal), u32 current vblank, payload.
 * advance is step without the picture. RAM bytes are in guest order, read a byte
 * at a time, followed on step by 320x240 top-down RGB8.
 */
#ifndef PORT_QA_STEP_H
#define PORT_QA_STEP_H
#include "base.h"

int qa_step_option(const char *arg, const char *value);
void qa_step_pad(HostPad *pad); /* before session_pad */
void qa_step_poll(void);       /* once after each presented guest frame */
#endif
