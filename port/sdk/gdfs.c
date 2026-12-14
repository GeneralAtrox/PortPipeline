/* Platform layer: the gdFs file system (Shinobi's GD-ROM library) over the disc image, read at run time through
 * the host (platform.h host_disc_*). Every read is synchronous: it is done when the call returns.
 *
 * A 16-byte directory header ends with the LBA and size used by gdFsSetDir. The 44-byte entries
 * omit "." and ".." so recursive directory walks terminate.
 *
 * gdFsGetStat: games wait while it returns 1, the "transfer busy" value, so a finished transfer returns 2.
 * Streaming readers (Gd_StreamGetStat, Gd_ServerTick) see each request accepted and already done.
 * Needs from the game's headers: none. GDFS, GDFS_DIRREC (pointers to the structs defined here), SdkProc and the
 * GDD_ constants come from the game's headers when they declare them, else from port/sdk/sdk_types.h through game.h
 * (sdk_auto.type_lines); the function names as the game's registry has them (Gd_* are registry names for library
 * functions with no SDK name; tools/gen_port.py replaces only the names the registry declares). Takes over the
 * game's library only with: gdFsInit. (sdk_auto.py: else the game's own gdFsInit and these handles would mix.) */
#include "game.h"
#include "platform.h"

/* The library's return codes and entry flags, by value (the game compares against these numbers). */
#define FS_ERR_OK 0
#define FS_ERR_DISC (-5)
#define FS_ERR_DIRREC (-6)
#define FS_ERR_NOTFOUND (-8)
#define FS_ERR_ILLHNDL (-10)
#define FS_ERR_NOTDIR (-11)
#define FS_ERR_DIROVER (-12)
#define FS_ERR_32ALIGN (-14)
#define FS_ERR_SIZE (-15)
#define FS_ERR_SEEK (-16)
#define FS_ERR_READ (-19)
#define FS_ERR_EOF (-22)
#define FS_ENTRY_EXISTS 0x01u
#define FS_ENTRY_DIR 0x02u
#define FS_HANDLE_READY 1
#define FS_TRANSFER_DONE 2
#define GD_SECTOR 2048u
#define GD_MAX_OPEN 16
#define GD_MAX_LIST 0x400
#define GD_NAME 32

typedef struct GdfsEntry {
    u32 fad, size;
    u8 flags, sid;
    char name[GD_NAME];
    u8 pad[2];
} GdfsEntry; /* 0x2c bytes */

struct GdfsDirRec {
    s32 count, max_entries;
    u32 dir_lba, dir_size; /* the SDK's dir_fad and pad slots */
    GdfsEntry entries[1];
};

#include "gdfs_handle.h"

static struct GdfsHandle g_handles[GD_MAX_OPEN];
static HostDirEnt g_list[GD_MAX_LIST];
static u32 g_root_lba, g_root_size, g_cur_lba, g_cur_size;
static s32 g_mounted;
static s32 g_drive_stat = GDD_DRVSTAT_STANDBY;

static int is_sep(char c) { return c == '\\' || c == '/'; }
static char upper(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }

static int same_name(const char *a, const char *b)
{
    while (*a && upper(*a) == upper(*b)) a++, b++;
    return upper(*a) == upper(*b);
}

static int mount(void)
{
    if (!g_mounted && host_disc_root(&g_root_lba, &g_root_size)) {
        g_cur_lba = g_root_lba;
        g_cur_size = g_root_size;
        g_mounted = 1;
    }
    return g_mounted;
}

/* Resolves a directory path ("\\A\\B", "A/B", "X:\\A", ".", ".."; empty or NULL is the current directory). */
static s32 resolve_dir(const char *path, u32 *lba, u32 *size)
{
    const char *p = path;
    HostDirEnt e;
    char part[GD_NAME];
    *lba = g_cur_lba;
    *size = g_cur_size;
    if (!p) return FS_ERR_OK;
    for (const char *q = p; *q; q++)
        if (*q == ':') p = q + 1;
    if (is_sep(*p)) {
        *lba = g_root_lba;
        *size = g_root_size;
    }
    while (*p) {
        int n = 0;
        while (is_sep(*p)) p++;
        while (*p && !is_sep(*p))
            if (n < GD_NAME - 1) part[n++] = *p++;
            else p++;
        part[n] = 0;
        if (!n || (n == 1 && part[0] == '.')) continue;
        if (!host_disc_find(*lba, *size, part, &e)) return FS_ERR_NOTFOUND;
        if (!e.is_dir) return FS_ERR_NOTDIR;
        *lba = e.lba;
        *size = e.size;
    }
    return FS_ERR_OK;
}

s32 gdFsInit(s32 maxOpen, void *work, s32 maxDirent, void *dirBuffer)
{
    (void)maxOpen, (void)work, (void)maxDirent, (void)dirBuffer;
    if (!mount()) {
        port_log("gdfs: no ISO 9660 volume on the disc\n");
        return FS_ERR_DIRREC;
    }
    port_log("gdfs: root directory at LBA %u, %u bytes\n", g_root_lba, g_root_size);
    return FS_ERR_OK;
}

void gdFsFinish(void)
{
    for (int i = 0; i < GD_MAX_OPEN; i++) g_handles[i].used = 0;
    g_mounted = 0;
}

GDFS_DIRREC gdFsCreateDirhn(void *dirBuffer, s32 maxDirent)
{
    GDFS_DIRREC rec = (GDFS_DIRREC)dirBuffer;
    if (!rec || maxDirent <= 0) return NULL;
    rec->count = 0;
    rec->max_entries = maxDirent;
    rec->dir_lba = 0;
    rec->dir_size = 0;
    return rec;
}

s32 gdFsLoadDir(const char *dirName, GDFS_DIRREC dirRec)
{
    u32 lba, size;
    s32 max, n, err;
    if (!dirRec) return FS_ERR_DIRREC;
    if (!mount()) return FS_ERR_DIRREC;
    err = resolve_dir(dirName, &lba, &size);
    if (err != FS_ERR_OK) return err;
    max = dirRec->max_entries < GD_MAX_LIST ? dirRec->max_entries : GD_MAX_LIST;
    n = host_disc_list(lba, size, g_list, max);
    if (n == -1) return FS_ERR_READ;
    if (n == -2) {
        port_log("gdfs: %s has more than %d entries\n", dirName ? dirName : "(current)", max);
        return FS_ERR_DIROVER;
    }
    for (s32 i = 0; i < n; i++) {
        GdfsEntry *d = &dirRec->entries[i];
        int k = 0;
        d->fad = g_list[i].lba + GD_FAD_OFFSET;
        d->size = g_list[i].size;
        d->flags = (u8)(FS_ENTRY_EXISTS | (g_list[i].is_dir ? FS_ENTRY_DIR : 0u));
        d->sid = 0;
        for (; k < GD_NAME - 1 && g_list[i].name[k]; k++) d->name[k] = g_list[i].name[k];
        for (; k < GD_NAME; k++) d->name[k] = 0;
        d->pad[0] = d->pad[1] = 0;
    }
    dirRec->count = n;
    dirRec->dir_lba = lba;
    dirRec->dir_size = size;
    return FS_ERR_OK;
}

s32 gdFsSetDir(GDFS_DIRREC dirRec)
{
    if (!dirRec || !dirRec->dir_size) return FS_ERR_DIRREC;
    g_cur_lba = dirRec->dir_lba;
    g_cur_size = dirRec->dir_size;
    return FS_ERR_OK;
}

s32 gdFsChangeDir(const char *dirName)
{
    u32 lba, size;
    s32 err;
    if (!mount()) return FS_ERR_DIRREC;
    err = resolve_dir(dirName, &lba, &size);
    if (err == FS_ERR_OK) {
        g_cur_lba = lba;
        g_cur_size = size;
    }
    return err;
}

/* Finds a file: in dirRec's entries when the name has no directory part, else through the path. */
static s32 find_file(const char *fileName, GDFS_DIRREC dirRec, u32 *lba, u32 *size)
{
    const char *base = fileName;
    HostDirEnt e;
    char dir[256];
    u32 dlba, dsize;
    int n = 0;
    s32 err;
    for (const char *q = fileName; *q; q++)
        if (is_sep(*q) || *q == ':') base = q + 1;
    if (base == fileName && dirRec) {
        for (s32 i = 0; i < dirRec->count; i++) {
            const GdfsEntry *d = &dirRec->entries[i];
            if ((d->flags & FS_ENTRY_DIR) || !same_name(d->name, fileName)) continue;
            *lba = d->fad - GD_FAD_OFFSET;
            *size = d->size;
            return FS_ERR_OK;
        }
        return FS_ERR_NOTFOUND;
    }
    for (const char *q = fileName; q < base && n < (int)sizeof dir - 1; q++) dir[n++] = *q;
    dir[n] = 0;
    err = resolve_dir(n ? dir : NULL, &dlba, &dsize);
    if (err != FS_ERR_OK) return err;
    if (!host_disc_find(dlba, dsize, base, &e) || e.is_dir) return FS_ERR_NOTFOUND;
    *lba = e.lba;
    *size = e.size;
    return FS_ERR_OK;
}

static GDFS open_file(const char *name, u32 lba, u32 size)
{
    for (int i = 0; i < GD_MAX_OPEN; i++) {
        GDFS h = &g_handles[i];
        if (h->used) continue;
        h->used = 1;
        h->fad = lba + GD_FAD_OFFSET;
        h->transfer = FS_TRANSFER_DONE;
        h->status = FS_HANDLE_READY;
        h->error = FS_ERR_OK;
        h->size = size;
        h->sectors = (s32)((size + GD_SECTOR - 1) / GD_SECTOR);
        h->pos = h->completed = 0;
        h->logged = 0;
        int n;
        for (n = 0; n < GD_NAME - 1 && name[n]; n++) h->name[n] = name[n];
        h->name[n] = 0;
        return h;
    }
    port_log("gdfs: no free handle for %s\n", name);
    return NULL;
}

GDFS gdFsOpen(const char *fileName, GDFS_DIRREC dirRec)
{
    u32 lba, size;
    if (!fileName || !mount() || find_file(fileName, dirRec, &lba, &size) != FS_ERR_OK) return NULL;
    return open_file(fileName, lba, size);
}

GDFS gdFsOpenRange(s32 fad, s32 sectors)
{
    if (fad < (s32)GD_FAD_OFFSET || sectors <= 0 || (u32)sectors > 0x7fffffffu / GD_SECTOR || !mount()) return NULL;
    return open_file("sector range", (u32)fad - GD_FAD_OFFSET, (u32)sectors * GD_SECTOR);
}

void gdFsClose(GDFS gdfs) { if (gdfs) gdfs->used = 0; }

static int valid(GDFS h) { return h && h->used; }

s32 gdFsGetFileSize(GDFS gdfs, s32 *size)
{
    if (!valid(gdfs)) return 0; /* FALSE */
    *size = (s32)gdfs->size;
    return 1;
}

s32 gdFsGetFileSctSize(GDFS gdfs, s32 *sectors)
{
    if (!valid(gdfs)) return 0;
    *sectors = gdfs->sectors;
    return 1;
}

s32 gdFsSeek(GDFS gdfs, s32 offset, s32 origin)
{
    s32 pos;
    if (!valid(gdfs)) return FS_ERR_ILLHNDL;
    pos = origin == GDD_SEEK_CUR ? gdfs->pos + offset : origin == GDD_SEEK_END ? gdfs->sectors + offset : offset;
    if (pos < 0 || pos > gdfs->sectors) return FS_ERR_SEEK;
    gdfs->pos = pos;
    return FS_ERR_OK;
}

s32 gdFsTell(GDFS gdfs) { return valid(gdfs) ? gdfs->pos : FS_ERR_ILLHNDL; }
u32 gdfs_lba(GDFS gdfs) { return valid(gdfs) ? gdfs->fad - GD_FAD_OFFSET + (u32)gdfs->pos : 0u; } /* platform.h: for a read behind */

/* Reads whole sectors from the position; a read that runs past the end stops there and zero-fills the rest. */
s32 gdFsRead(GDFS gdfs, s32 sectors, void *buffer)
{
    s32 count;
    u8 *out = (u8 *)buffer;
    if (!valid(gdfs)) return FS_ERR_ILLHNDL;
    gdfs->completed = 0;
    if (sectors < 0) return FS_ERR_SIZE;
    /* A zero-length request succeeds even at EOF. */
    if (sectors == 0) return FS_ERR_OK;
    if (gdfs->pos >= gdfs->sectors) return FS_ERR_EOF;
    count = gdfs->sectors - gdfs->pos < sectors ? gdfs->sectors - gdfs->pos : sectors;
    if (!host_disc_read(gdfs_lba(gdfs), (u32)count, out)) {
        port_log("gdfs: read error at LBA %u\n", gdfs_lba(gdfs));
        return FS_ERR_READ;
    }
    for (u32 i = (u32)count * GD_SECTOR; i < (u32)sectors * GD_SECTOR; i++) out[i] = 0;
    if (!gdfs->logged) {
        gdfs->logged = 1; /* one line per open: which file lands where (a game's overlay slots show here) */
        port_log("gdfs: read %s: %d of %d sectors at pos %d -> %08x\n", gdfs->name, count, gdfs->sectors, gdfs->pos,
                 (u32)(uintptr_t)buffer);
    }
    gdfs->completed = count;
    gdfs->pos += count;
    return FS_ERR_OK;
}

/* Return sectors accepted, not a success code. Streaming readers retry while zero. */
s32 gdFsReqRd32(GDFS gdfs, s32 sectors, void *buffer)
{
    s32 count;
    if (!valid(gdfs)) return FS_ERR_ILLHNDL;
    gdfs->completed = 0;
    if (((uintptr_t)buffer & 31u) != 0) return FS_ERR_32ALIGN;
    count = gdfs->sectors - gdfs->pos < sectors ? gdfs->sectors - gdfs->pos : sectors;
    if (count <= 0) return 0;
    return gdFsRead(gdfs, count, buffer) == FS_ERR_OK ? count : FS_ERR_READ;
}

s32 gdFsGetStat(GDFS gdfs) { return valid(gdfs) ? FS_TRANSFER_DONE : FS_ERR_ILLHNDL; }

/* A handle's error status (the library's gdFsGetErrStat field): every read has ended without an error. */
s32 Gd_StreamGetStat(void *stream) { return valid((GDFS)stream) ? FS_ERR_OK : FS_ERR_ILLHNDL; }

void Gd_ServerTick(void) {} /* the library's server step: reads are done when their call returns */

void gdFsEntryErrFuncAll(SdkProc func, void *obj) { (void)func, (void)obj; } /* reads never fail asynchronously */

s32 Gd_RemountDisc(void)
{
    g_mounted = 0;
    return mount() ? FS_ERR_OK : FS_ERR_DIRREC;
}

/* The drive's CD audio plays the image's audio tracks (platform.h host_cd_*). A play that ends leaves the drive in
 * pause, as on the console, which is how games see a track end. An image without the tracks plays silence. */
static int g_da_live; /* the drive status follows host_cd_playing */

s32 gdFsGetDrvStat(void)
{
    if (g_drive_stat == GDD_DRVSTAT_PLAY && g_da_live && !host_cd_playing()) g_drive_stat = GDD_DRVSTAT_PAUSE;
    return g_drive_stat;
}
s32 gdFsReqDrvStat(void) { return FS_ERR_OK; }

/* The system handle is ready after a synchronous drive command, including CD-DA stop.
 * This is the handle state (1), distinct from gdFsGetStat's completed transfer (2). */
static struct GdfsHandle g_system;
GDFS Gd_GetSystemHandle(void) { return g_mounted ? &g_system : NULL; }

s32 Gd_FsGetHandleStatus(GDFS gdfs)
{
    int ready = gdfs == &g_system ? g_mounted : valid(gdfs);
    return ready ? FS_HANDLE_READY : FS_ERR_ILLHNDL;
}

s32 gdFsDaPlay(s32 firstTrack, s32 lastTrack, s32 repeat)
{
    g_da_live = host_cd_play((u32)firstTrack, (u32)lastTrack, (u32)repeat);
    g_drive_stat = GDD_DRVSTAT_PLAY;
    return FS_ERR_OK;
}

s32 Gd_DaStop(void)
{
    host_cd_stop();
    g_da_live = 0;
    g_drive_stat = GDD_DRVSTAT_STANDBY;
    return FS_ERR_OK;
}

s32 Gd_DaPause(void)
{
    host_cd_pause(1);
    g_drive_stat = GDD_DRVSTAT_PAUSE;
    return FS_ERR_OK;
}

s32 Gd_DaResume(void)
{
    host_cd_pause(0);
    g_drive_stat = GDD_DRVSTAT_PLAY;
    return FS_ERR_OK;
}

/* The table of contents of the high-density area (area 1), from the image's track list. */
s32 Gd_GetToc(s32 area, u32 *toc)
{
    if (area != 1 || !host_disc_toc(toc)) return FS_ERR_DISC;
    return FS_ERR_OK;
}
