/* Platform layer: the memory card library (Shinobi's bu* calls) on host files. Each card is a 128 KB VMU flash image
 * (sdk/vmu_flash.c), kept in memory and written back whole to <save dir>/vmu_save_<socket>.bin after each change: the
 * file an emulator keeps, so saves move between them. A missing file is a freshly formatted card.
 *
 * Timing follows the library's. A TYPE_B call (save, load, delete, set attribute, the game file's save and rewrite) only accepts the request; the
 * work is done at once on the image, and the progress callback (once per block moved) and the completion callback
 * reach the game at the next vertical blank, or at its next buStat on that drive, which games spin on. Until then
 * the drive is busy. buInit calls the game's init callback before it returns; each card's mount (BUD_OP_MOUNT)
 * completes at the first vertical blank after it. With no workspace buInit instead reports OP_CONNECT
 * and the card's cache size. The game supplies that workspace later via buMountDisk.
 *
 * Cards: --vmu A1[,B1,..] picks the sockets (default A1; "none": no card). runtime/host.c places the files.
 *
 * Save file images (buMakeBackupFileImage, buAnalyzeBackupFileImage) are the VMS file layout every card holds: a
 * 0x80-byte header (the two comments, the game name, the icon count and speed, the eye-catch type, a CRC-16/CCITT
 * over the whole image taken with its own field 0, the data size), the icon palette at 0x60, the icons (512 bytes
 * each), the eye-catch, then the game's data; the image is a whole number of 512-byte blocks.
 *
 * Use types.h for the game's BUS_* records and SdkProc. The guest CRT in game.h conflicts with host save tracing.
 * List vmu_flash with this module in game.json "sdk". */
#include <string.h>
#include "save_trace.h"
#include "port_config.h"
#include "types.h"
#include "dc_vmu.h"
#include "vmu_flash.h"
#include "port.h"
#include "dc_rewind_region.h" /* dc_vmu.h normally selects this via GAME_H */
#define DRIVES 8
#define ERR_OK 0
#define ERR_BUSY (-1)
#define ERR_NO_DISK ((s32)0xffffff01u)
#define ERR_DISK_FULL ((s32)0xffffff04u)
#define ERR_FILE_NOT_FOUND ((s32)0xffffff05u)
#define ERR_EXECFILE_EXIST ((s32)0xffffff09u)
#define OP_MOUNT 1
#define OP_UNMOUNT 2
#define OP_CONNECT 18
#define CACHE_BLOCKS 15 /* standard 128 KiB VMU, capacity class 0 */
#define ERR_PARAM ((s32)0xffffff00u)
#define OP_DELETEFILE 7
#define OP_DEFRAGDISK 9
#define OP_SETFILEATTR 0x0a
#define OP_LOADFILE 0x0b
#define OP_SAVEFILE 0x0c
#define OP_SAVEEXECFILE 0x0d
#define OP_LOADFILEEX 0x0e
#define OP_REWRITEEXECFILE 0x14
#define FLAG_COPY_MASK 0xffu /* buSaveFile's flag: the copy flag (BUD_FLAG_COPY) */

typedef s32 (*CompleteFn)(s32 drive, s32 op, s32 status, u32 param);
typedef s32 (*ProgressFn)(s32 drive, s32 op, s32 count, s32 max);

typedef struct Card {
    int connected, mounted, pending, online; /* online: dc_vmu_follow's; pending: a request whose callbacks have not reached the game yet */
    s32 op, status;
    u32 moved;            /* blocks the request moved, for the progress callback */
    u32 find;             /* buFindNextFile's next directory entry */
    u8 image[VMFS_SIZE];
} Card;

static Card g_bu_cards[DRIVES];
static int g_bu_running;
static CompleteFn g_bu_complete;
static ProgressFn g_bu_progress;

static void file_name(char *out, s32 drive)
{
    const char *f = "vmu_save_A1.bin";
    u32 i = 0;
    for (; f[i]; i++) out[i] = f[i];
    out[i] = '\0';
    out[9] = (char)('A' + drive / 2);
    out[10] = (char)('1' + drive % 2);
}

/* A TYPE_B request: done now; its callbacks wait for the next vertical blank (or buStat). */
static s32 request(s32 drive, s32 op, const char *file, s32 status, u32 moved, int changed)
{
    Card *c = &g_bu_cards[drive];
    char name[16];
    if (file)
        port_log("vmu: %c%d: %s %.12s: %s%08x, %u blocks\n", 'A' + drive / 2, 1 + drive % 2,
                 op == OP_SAVEFILE ? "save" : op == OP_SAVEEXECFILE ? "save game" : op == OP_REWRITEEXECFILE ? "rewrite game"
                 : op == OP_LOADFILE || op == OP_LOADFILEEX ? "load" : op == OP_DELETEFILE ? "delete" : "attribute",
                 file, status == ERR_OK ? "ok " : "error ", (u32)status, moved);
    c->pending = 1;
    c->op = op;
    c->status = status;
    c->moved = moved;
    if (changed && status == ERR_OK) {
        file_name(name, drive);
        if (!dc_vmu_write(name, c->image, VMFS_SIZE))
            port_log("vmu: cannot write %s: the change lasts only until the port exits\n", name);
    }
    return ERR_OK;
}

static int busy(s32 drive) { return drive < 0 || drive >= DRIVES || g_bu_cards[drive].pending; }

/* A TYPE_B call's card when it can take a request (NULL: the drive is busy), and *status NO_DISK when unmounted. */
static Card *take(s32 drive, s32 *status)
{
    if (busy(drive)) return NULL;
    if (g_bu_cards[drive].connected) dc_vmu_follow((u32)drive, g_bu_cards[drive].image, &g_bu_cards[drive].online, "vmu");
    *status = g_bu_cards[drive].mounted ? ERR_OK : ERR_NO_DISK;
    return &g_bu_cards[drive];
}

/* A query's (TYPE_A) card when it can answer, else NULL and the error to return. */
static Card *ready(s32 drive, s32 *err)
{
    *err = busy(drive) ? ERR_BUSY : ERR_NO_DISK;
    if (!busy(drive) && g_bu_cards[drive].connected)
        dc_vmu_follow((u32)drive, g_bu_cards[drive].image, &g_bu_cards[drive].online, "vmu");
    return !busy(drive) && g_bu_cards[drive].mounted ? &g_bu_cards[drive] : NULL;
}

static void deliver(s32 drive)
{
    Card *c = &g_bu_cards[drive];
    if (!c->pending) return;
    c->pending = 0;
    if (c->op == OP_UNMOUNT) c->mounted = 0;
    if (c->op == OP_MOUNT) c->mounted = c->status == ERR_OK;
    for (u32 k = 1; g_bu_progress && k <= c->moved; k++) g_bu_progress(drive, c->op, (s32)k, (s32)c->moved);
    if (g_bu_complete) g_bu_complete(drive, c->op, c->status, 0);
}

static void server(void *arg)
{
    (void)arg;
    for (s32 d = 0; g_bu_running && d < DRIVES; d++) deliver(d);
}

s32 buInit(s32 capacity, s32 drive, void *work, SdkProc func)
{
    u32 use = maple_card_sockets() & (u32)drive;
    (void)capacity;
    for (s32 d = 0; d < DRIVES; d++) {
        Card *c = &g_bu_cards[d];
        c->connected = c->mounted = c->pending = 0;
        c->status = ERR_OK;
        if (!((use >> d) & 1u)) continue;
        c->online = -1;
        if (dc_vmu_follow((u32)d, c->image, &c->online, "vmu") == 2)
            port_log("vmu: %c%d: its root block fixed (kept at the next save)\n", 'A' + d / 2, 1 + d % 2);
        c->connected = 1;
        request(d, work ? OP_MOUNT : OP_CONNECT, NULL, work ? ERR_OK : CACHE_BLOCKS, 0, 0);
    }
    g_bu_running = 1;
    port_add_vblank_task(server, NULL);
    if (func) { /* a guest address, or host code in the game's P0 form (runtime/dispatch.c) */
        PortCodeFn init = port_code_function((u32)(uintptr_t)func);
        if (init) init();
        else port_missing_dispatch((u32)(uintptr_t)func);
    }
    return ERR_OK;
}

s32 buMountDisk(s32 drive, void *work, s32 size)
{
    if (!work || size < (s32)(CACHE_BLOCKS * VMFS_BLOCK + 32u)) return ERR_PARAM;
    if (busy(drive)) return ERR_BUSY;
    return request(drive, OP_MOUNT, NULL, g_bu_cards[drive].connected ? ERR_OK : ERR_NO_DISK, 0, 0);
}

s32 buUnmount(s32 drive)
{
    if (busy(drive)) return ERR_BUSY;
    return request(drive, OP_UNMOUNT, NULL, g_bu_cards[drive].mounted ? ERR_OK : ERR_NO_DISK, 0, 0);
}

s32 buExit(void)
{
    for (s32 d = 0; d < DRIVES; d++)
        if (g_bu_cards[d].pending) return ERR_BUSY;
    g_bu_running = 0;
    return ERR_OK;
}

void buSetCompleteCallback(SdkProc func) { g_bu_complete = (CompleteFn)func; }
void buSetProgressCallback(SdkProc func) { g_bu_progress = (ProgressFn)func; }

s32 buStat(s32 drive)
{
    if (drive >= 0 && drive < DRIVES) deliver(drive);
    return ERR_OK;
}

/* Unlike buStat this query never advances a pending request. The drive's
 * result becomes visible when the completion callback can observe it. */
s32 buGetLastError(s32 drive)
{
    return busy(drive) ? ERR_BUSY : g_bu_cards[drive].status;
}

s32 buSaveFile(s32 drive, const char *fileName, const void *buffer, u32 blocks, const BUS_TIME *time, u32 flag)
{
    s32 status;
    Card *c = take(drive, &status);
    if (!c) return ERR_BUSY;
    if (status == ERR_OK) {
        int r = vmfs_save(c->image, fileName, (const u8 *)buffer, blocks, (const u8 *)time, (u8)(flag & FLAG_COPY_MASK));
        status = r == VMFS_OK ? ERR_OK : r == VMFS_GAME ? ERR_EXECFILE_EXIST : ERR_DISK_FULL;
    }
    if (status == ERR_OK) SAVE_TRACE("dreamcast", "write", fileName, 12, (u32)(uintptr_t)buffer,
        0, blocks * 512u, "\"drive\":%d,\"blocks\":%u", drive, blocks);
    return request(drive, OP_SAVEFILE, fileName, status, status == ERR_OK ? blocks : 0, 1);
}

s32 buLoadFile(s32 drive, const char *fileName, void *buffer, u32 blocks)
{
    s32 status;
    Card *c = take(drive, &status);
    u32 moved = 0;
    int i;
    if (!c) return ERR_BUSY;
    if (status == ERR_OK) {
        i = vmfs_find(c->image, fileName);
        status = i < 0 ? ERR_FILE_NOT_FOUND : ERR_OK;
        if (i >= 0) moved = vmfs_load(c->image, (u32)i, (u8 *)buffer, blocks);
    }
    if (status == ERR_OK) SAVE_TRACE("dreamcast", "read", fileName, 12, (u32)(uintptr_t)buffer,
        0, moved * 512u, "\"drive\":%d,\"blocks\":%u", drive, moved);
    return request(drive, OP_LOADFILE, fileName, status, moved, 0);
}

s32 buSaveExecFile(s32 drive, const char *fileName, const void *buffer, u32 blocks, const BUS_TIME *time, u32 flag)
{
    s32 status;
    Card *c = take(drive, &status);
    if (!c) return ERR_BUSY;
    if (status == ERR_OK) {
        int r = vmfs_save_game(c->image, fileName, (const u8 *)buffer, blocks, (const u8 *)time, (u8)(flag & FLAG_COPY_MASK));
        status = r == VMFS_OK ? ERR_OK : r == VMFS_GAME ? ERR_EXECFILE_EXIST : ERR_DISK_FULL;
    }
    return request(drive, OP_SAVEEXECFILE, fileName, status, status == ERR_OK ? blocks : 0, 1);
}

s32 buRewriteExecFile(s32 drive, const char *fileName, const void *buffer, u32 start, u32 blocks)
{
    s32 status;
    Card *c = take(drive, &status);
    u32 moved = 0;
    int i;
    if (!c) return ERR_BUSY;
    if (status == ERR_OK) {
        i = vmfs_find(c->image, fileName);
        status = i < 0 ? ERR_FILE_NOT_FOUND : ERR_OK;
        if (i >= 0) moved = vmfs_rewrite(c->image, (u32)i, (const u8 *)buffer, start, blocks);
    }
    return request(drive, OP_REWRITEEXECFILE, fileName, status, moved, 1);
}

s32 buLoadFileEx(s32 drive, const char *fileName, void *buffer, u32 start, u32 blocks)
{
    s32 status;
    Card *c = take(drive, &status);
    u32 moved = 0;
    int i;
    if (!c) return ERR_BUSY;
    if (status == ERR_OK) {
        i = vmfs_find(c->image, fileName);
        status = i < 0 ? ERR_FILE_NOT_FOUND : ERR_OK;
        if (i >= 0) moved = vmfs_load_from(c->image, (u32)i, (u8 *)buffer, start, blocks);
    }
    if (status == ERR_OK) SAVE_TRACE("dreamcast", "read", fileName, 12, (u32)(uintptr_t)buffer,
        start * 512u, moved * 512u, "\"drive\":%d,\"blocks\":%u", drive, moved);
    return request(drive, OP_LOADFILEEX, fileName, status, moved, 0);
}

/* Data files fill the card from its top, so block 0 up is already as free as a defrag would leave it. */
s32 buDefragDisk(s32 drive, void *work)
{
    s32 status;
    Card *c = take(drive, &status);
    (void)work;
    if (!c) return ERR_BUSY;
    return request(drive, OP_DEFRAGDISK, NULL, status, 0, 0);
}

s32 buDeleteFile(s32 drive, const char *fileName)
{
    s32 status;
    Card *c = take(drive, &status);
    int i;
    if (!c) return ERR_BUSY;
    if (status == ERR_OK) {
        i = vmfs_find(c->image, fileName);
        status = i < 0 ? ERR_FILE_NOT_FOUND : ERR_OK;
        if (i >= 0) vmfs_delete(c->image, (u32)i);
    }
    return request(drive, OP_DELETEFILE, fileName, status, 0, 1);
}

/* The header offset is ignored, as the library documents. */
s32 buSetFileAttr(s32 drive, const char *fileName, u32 header, s32 copyFlag)
{
    s32 status;
    Card *c = take(drive, &status);
    int i;
    (void)header;
    if (!c) return ERR_BUSY;
    if (status == ERR_OK) {
        i = vmfs_find(c->image, fileName);
        status = i < 0 ? ERR_FILE_NOT_FOUND : ERR_OK;
        if (i >= 0) vmfs_entry(c->image, (u32)i)[1] = (u8)copyFlag;
    }
    return request(drive, OP_SETFILEATTR, fileName, status, 0, 1);
}

s32 buIsExistFile(s32 drive, const char *fileName)
{
    s32 err;
    Card *c = ready(drive, &err);
    return !c ? err : vmfs_find(c->image, fileName) < 0 ? ERR_FILE_NOT_FOUND : ERR_OK;
}

s32 buGetFileSize(s32 drive, const char *fileName)
{
    s32 err;
    Card *c = ready(drive, &err);
    int i = c ? vmfs_find(c->image, fileName) : -1;
    return !c ? err : i < 0 ? ERR_FILE_NOT_FOUND : (s32)vmfs_rd16(vmfs_entry(c->image, (u32)i) + 0x18);
}

/* BUS_FILEINFO {u32 filesize; u16 blocks; u8 type (1: a game), copyflag; u16 headerofs; BUS_TIME time}. */
s32 buGetFileInfo(s32 drive, const char *fileName, BUS_FILEINFO *info)
{
    s32 err;
    Card *c = ready(drive, &err);
    int i = c ? vmfs_find(c->image, fileName) : -1;
    u8 out[18];
    const u8 *e;
    if (!c) return err;
    if (i < 0) return ERR_FILE_NOT_FOUND;
    e = vmfs_entry(c->image, (u32)i);
    vmfs_wr16(out, vmfs_rd16(e + 0x18) * VMFS_BLOCK); /* filesize: a u32, at most 200 * 512 */
    vmfs_wr16(out + 2, vmfs_rd16(e + 0x18) * VMFS_BLOCK >> 16);
    vmfs_wr16(out + 4, vmfs_rd16(e + 0x18));
    out[6] = (u8)(e[0] == VMFS_TYPE_GAME);
    out[7] = e[1];
    vmfs_wr16(out + 8, vmfs_rd16(e + 0x1a));
    vmfs_bus_time(out + 10, e + 0x10);
    vmfs_copy((u8 *)info, out, sizeof out);
    return ERR_OK;
}

/* BUS_DISKINFO {u8 volume[32]; u16 total_blocks, total_user_blocks, free_blocks, free_user_blocks,
 * total_exe_blocks, free_exe_blocks, block_size, icon_no; BUS_TIME time}. */
s32 buGetDiskInfo(s32 drive, BUS_DISKINFO *info)
{
    s32 err;
    Card *c = ready(drive, &err);
    u8 out[0x38];
    const u8 *root;
    _Static_assert(sizeof(BUS_DISKINFO) == 0x38, "BUS_DISKINFO is 0x38 bytes");
    if (!c) return err;
    root = vmfs_root(c->image);
    vmfs_copy(out, root + 0x10, 0x20);
    vmfs_wr16(out + 0x20, VMFS_BLOCKS);
    vmfs_wr16(out + 0x22, VMFS_USER_BLOCKS);
    vmfs_wr16(out + 0x24, vmfs_free(c->image));
    vmfs_wr16(out + 0x26, vmfs_free(c->image));
    vmfs_wr16(out + 0x28, VMFS_USER_BLOCKS);
    vmfs_wr16(out + 0x2a, vmfs_free_from_start(c->image));
    vmfs_wr16(out + 0x2c, VMFS_BLOCK);
    vmfs_wr16(out + 0x2e, vmfs_rd16(root + 0x4e));
    vmfs_bus_time(out + 0x30, root + 0x30);
    vmfs_copy((u8 *)info, out, sizeof out);
    return ERR_OK;
}

/* The directory in order; fileName gets "" and the result is BUD_ERR_FILE_NOT_FOUND past the last file. */
static s32 find_from(s32 drive, char *fileName, int first)
{
    s32 err;
    Card *c = ready(drive, &err);
    fileName[0] = '\0';
    if (!c) return err;
    if (first) c->find = 0;
    for (; c->find < VMFS_ENTRIES; c->find++)
        if (vmfs_entry(c->image, c->find)[0]) {
            vmfs_name(vmfs_entry(c->image, c->find++), fileName);
            return ERR_OK;
        }
    return ERR_FILE_NOT_FOUND;
}

s32 buFindFirstFile(s32 drive, char *fileName) { return find_from(drive, fileName, 1); }
s32 buFindNextFile(s32 drive, char *fileName) { return find_from(drive, fileName, 0); }

/* The file images (sg_bup.h), for a game whose headers name BUS_BACKUPFILEHEADER (gen_port: PORT_BU_FILE_IMAGE). */
#ifdef PORT_BU_FILE_IMAGE
#include "bu_vmu_image.h"

s32 buMakeBackupFileImage(void *buf, const BUS_BACKUPFILEHEADER *header) { return image_make(buf, header); }
s32 buAnalyzeBackupFileImage(BUS_BACKUPFILEHEADER *header, void *buf) { return image_analyze(header, buf); }
#endif
