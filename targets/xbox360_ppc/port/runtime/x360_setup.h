/* Xbox 360 setup (the launcher contract's --setup-only and --verify-assets; base/install.c calls console_install):
 * the player's own disc image, Xbox Live Arcade package or extracted game folder becomes the files a play run reads,
 *
 *   WORK\assets\image.bin    the title's default.xex decrypted, expanded and its imports resolved (tools/xex.py extract)
 *   WORK\assets\data\...     every file of the disc or package (XB_GAME_DIR, game:)
 *
 * x360_source.c reads a folder or an XDVDFS disc (tools/xiso.py), x360_stfs.c an STFS package (tools/stfs.py),
 * x360_xex.c and x360_lzx.c the executable (tools/xex.py, lzx.py), x360_setup.c does the setup itself. None of the
 * game's files ship with the port: setup makes them from what the player has. */
#ifndef X360_SETUP_H
#define X360_SETUP_H

#include <stddef.h>
#include <stdio.h>
#include "base.h"

typedef struct XsEntry {
    char *path; /* relative to the disc's root, '\\' between folders, as the disc names it */
    u64 where;  /* a disc: the byte offset of its data; a package: its first block */
    u64 size;
    u32 blocks; /* a package: its block count */
    u8 dir, consecutive;
} XsEntry;

enum { XS_FOLDER = 1, XS_DISC, XS_PACKAGE };

typedef struct XsSource {
    int kind;
    char root[1024]; /* a folder: the folder holding default.xex; else the file */
    FILE *f;
    XsEntry *e;
    unsigned n, cap;
    u64 first;       /* a package: the byte offset of block 0 */
    u32 allocated;   /* a package: its allocated block count */
    int sex;         /* a package: hash blocks per run, log 2 (0: one, 1: two) */
    int separation;
} XsSource;

typedef int (*XsSink)(void *ctx, const u8 *bytes, size_t n); /* 1 to go on */

/* x360_source.c */
int xs_open(XsSource *s, const char *path, char *why, size_t cap); /* 0, or 4 (not readable) with why */
void xs_close(XsSource *s);
int xs_add(XsSource *s, const char *path, u64 where, u64 size, int dir); /* 1, or 0 when out of memory */
int xs_find(const XsSource *s, const char *path);                        /* the entry's index (case ignored), or -1 */
int xs_stream(XsSource *s, const XsEntry *e, XsSink sink, void *ctx);    /* 1 when the whole file went to sink */
int xs_read_at(XsSource *s, u64 at, void *buf, size_t n);                /* 1 when n bytes were read at byte at */

/* x360_stfs.c */
int xs_open_package(XsSource *s, const u8 *head, char *why, size_t cap); /* head: the file's first 0x400 bytes */
int xs_package_stream(XsSource *s, const XsEntry *e, XsSink sink, void *ctx);

/* An imported kernel variable and the value its slot was given. The game's image records them (fixed 0); a title DLL's
 * image (fixed 1) takes the game's values, as games/renegade_ops/join.py does, so both share one block per variable. */
typedef struct { char lib[40]; u16 ord; u32 value; } XsVar;
typedef struct { XsVar *v; unsigned n, cap; int fixed; } XsVars;

/* x360_xex.c: the loaded image (image.bin) of an XEX2 file, tried with each master key in turn. 0, else 5 (not this
 * kind of file, or it does not decrypt or expand) with why. *img is malloc'd, *entry the entry point, *load the load
 * address. vars may be NULL. */
int xs_xex_image(const u8 *xex, size_t n, const u8 (*keys)[16], int nkeys, u8 **img, u32 *size, u32 *entry, u32 *load,
                 XsVars *vars, char *why, size_t cap);
int xs_aes_decrypt(const u8 key[16], int cbc, u8 *data, size_t n); /* in place, zero IV; 1 ok */

/* x360_lzx.c: LZX "normal" compression (tools/lzx.py): 1, or 0 with why */
int xs_lzx_expand(const u8 *payload, size_t n, u32 first_size, const u8 first_sha1[20], u32 window, u8 *out, u32 out_size,
                  char *why, size_t cap);

#endif
