/* Level forcing for the QA sweep (tools/qa/level_sweep.py): the kit serves one game file in another's place, or pokes
 * the game's memory, from the command line, so a sweep reaches every level without playing to it. Off unless asked for.
 *   --qa-vfs FROM=TO | @FILE   serve TO when the game opens FROM (TO "-": FROM is missing). FROM* matches a prefix;
 *                              TO* then keeps the rest of the name. The first matching rule wins.
 *   --qa-vfs-trace FILE        write each file the game opens, once
 *   --qa-ram ADDR=VAL[@V1[:V2]][?GADDR:GSZ==GVAL] | @FILE
 *                              write VAL at ADDR (hex): on each vertical blank V1 to V2, once at the first from V1, or
 *                              always; with ?, only while the GSZ bytes at GADDR are GVAL. VAL: u8: u16: u32: (low
 *                              byte first), be16: be32:, hex:AABB, str:TEXT (with its NUL), or 0x sized by its digits
 *   --qa-ram-dump FILE@V:ADDR:SIZE   at vertical blank V, write SIZE bytes from ADDR (hex) to FILE */
#ifndef PORT_QA_FORCE_H
#define PORT_QA_FORCE_H

#include <stddef.h>
#include "base.h"

int qa_force_option(const char *arg, const char *value); /* 2: taken; 0: not ours */
void qa_force_poll(u32 vblank);                          /* once a frame: the --qa-ram rules and the dump */
/* The path a kit's file lookup opens for the game's path: path itself (the same pointer), buf (redirected) or NULL
 * (the file is to be missing). qa_force_vfs also traces it; a kit that redirects apart from opening takes the two. */
const char *qa_force_vfs(const char *path, char *buf, size_t cap);
const char *qa_force_redirect(const char *path, char *buf, size_t cap);
void qa_force_opened(const char *path);
int qa_force_tracing(void);

#endif
