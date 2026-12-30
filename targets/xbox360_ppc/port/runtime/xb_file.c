/* The game's files: the kernel's file calls on the host's file system. XB_GAME_DIR is the package's contents on disk (tools/stfs.py extracts
 * them), and it stands for the "game:" drive. A path on any other drive stops, so each is answered on purpose. Like every import, a call is
 * written when a run stops on it, and its case names that stop. */
#include "save_trace.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "xb.h"
#include "xb_game.h"
#include "console.h"
#include "qa_force.h"
const char *xb_trace_member(const char *path);
/* A file the game holds: a token in a range of its own, so that NtClose can tell it from a kernel handle. Its position is the host handle's, so a
 * read or write at an offset (a seek, then the transfer) holds the file's lock: Too Human's loader thread 82767520 and its render thread's stream
 * reads (82a6f128) run at once, and two seeks before two reads gave each the other's data */
#define FILE_BASE 0x7FFF0000u
#define FILE_MAX 1024
typedef struct { int used, disc; char path[MAX_PATH]; HANDLE find; int started, listed; HANDLE h; SRWLOCK at; } XbFile;   /* listed: a directory query gave an entry */
static XbFile s_files[FILE_MAX];
static SRWLOCK s_files_lock = SRWLOCK_INIT;
/* The last reads, so a stop on an overwritten object can name a read that landed on it: where in guest memory, and from which file
 * and where in it (Too Human's heap was found full of "0000" at a fault) */
#define READ_RING 4096u   /* the recent reads a stop can name */
static struct { u32 buf, len, file; u64 at; } s_reads[READ_RING];
static volatile LONG s_read_n;
void xb_file_reads_over(u32 lo, u32 hi)
{
    LONG n = s_read_n, i, first = n > (LONG)READ_RING ? n - (LONG)READ_RING : 0, shown = 0;
    for (i = n - 1; i >= first && shown < 8; i--) {   /* the newest eight */
        unsigned k = (unsigned)i & (READ_RING - 1);
        if (s_reads[k].buf < hi && lo < s_reads[k].buf + s_reads[k].len && ++shown)
            port_log("read %ld (of %ld) over it: %08x + %x from %s at %llx\n", i, n, s_reads[k].buf, s_reads[k].len,
                     s_files[s_reads[k].file].path, s_reads[k].at);
    }
}
/* The reads since the last call, for the run's samples (XB_SAMPLE): how many, how much, and the newest one's file: a load still going, or nothing read */
void xb_file_reads_since(void)
{
    static LONG last;
    LONG n = s_read_n, i, first = last > n - (LONG)READ_RING ? last : n - (LONG)READ_RING;
    unsigned long long bytes = 0;
    for (i = first; i < n; i++) bytes += s_reads[(unsigned)i & (READ_RING - 1)].len;
    port_log("file reads since the last sample: %ld, %llu bytes%s%s\n", n - last, bytes, n > last ? ", newest from " : "",
             n > last ? s_files[s_reads[(unsigned)(n - 1) & (READ_RING - 1)].file].path : "");
    last = n;
}
static u32 file_new(const char *path, int disc)
{
    unsigned i;
    AcquireSRWLockExclusive(&s_files_lock);
    for (i = 0; i < FILE_MAX && s_files[i].used; i++) {}
    if (i == FILE_MAX) xb_stop("out_of_memory", "open files", i);
    memset(&s_files[i], 0, sizeof s_files[i]);
    s_files[i].used = 1;
    s_files[i].disc = disc;
    s_files[i].find = INVALID_HANDLE_VALUE;
    strcpy(s_files[i].path, path);
    ReleaseSRWLockExclusive(&s_files_lock);
    return FILE_BASE + 4u * i;
}

static XbFile *file_of(u32 guest)
{
    u32 n = (guest - FILE_BASE) >> 2;
    if (guest < FILE_BASE || n >= FILE_MAX || !s_files[n].used) xb_stop("bad_handle", "a file the port did not open", guest);
    return &s_files[n];
}

/* struct { u16 length, u16 room, u32 text } *, in guest memory */
static void ansi_of(u32 str, char *out, unsigned room)
{
    u32 n = rd16(str), p = rd32(str + 4), i;
    if (n >= room) xb_stop("bad_path", "a path longer than the host's", n);
    for (i = 0; i < n; i++) out[i] = (char)rd8(p + i);
    out[n] = 0;
}

/* Unmounted drives return a missing path. Do not redirect optional title updates to the base game. */
static const char *const s_unmounted[] = {
    "update:",          /* Puzzle Quest 2: 828350a8 probes update:\Update.zip after opening game:\Assets.zip. */
    "ShaderDumpxe:",    /* Too Human: 231 under 82983fe0 on the render thread, a shader dump folder ("ShaderDump" joined to xe:\CompareBackEnds) */
    0
};

/* Resolve the host path and return whether it belongs to the read-only game mount. An unmounted drive leaves an empty path. */
static int host_path(u32 attrs, char *out, unsigned room)
{
    char name[MAX_PATH];
    const char *dir = getenv("XB_GAME_DIR");
    size_t n, at = 5;
    unsigned k;
    ansi_of(rd32(attrs + 4), name, sizeof name);
    if (xb_content_path(name, out, room)) return 0;
    for (k = 0; s_unmounted[k]; k++)
        if (!_strnicmp(name, s_unmounted[k], strlen(s_unmounted[k]))) { out[0] = 0; return 0; }
    if (!_strnicmp(name, "d:", 2)) at = 2;   /* the disc the title started from, the same files: Too Human, first stop 8312ecec on its loader thread 82767520, d:\datatables\ */
#ifdef XB_UNMOUNTED_RELATIVE
    /* No device for a relative path, e.g. the optional debugbookmarks_ttp.txt. */
    else if (!strchr(name, ':')) { out[0] = 0; return 0; }
#endif
    else if (_strnicmp(name, "game:", 5)) {
        port_log("file path on another drive: \"%s\"\n", name);
        xb_stop("file_drive", name, attrs);
    }
    if (!dir) dir = host_arg("--game-dir");
    if (!dir) xb_stop("no_game_dir", "neither XB_GAME_DIR nor --game-dir is set", 0);
    char vfs[MAX_PATH] = "\\";
    const char *rest = name + at, *to = qa_force_vfs(rest, vfs + 1, sizeof vfs - 1); /* --qa-vfs */
    if (!to) { out[0] = 0; return 0; }
    if (to != rest) { for (char *c = vfs; *c; c++) if (*c == '/') *c = '\\'; rest = vfs; }
    if (strlen(dir) + strlen(rest) >= room) xb_stop("bad_path", "a path longer than the host's", attrs);
    strcpy(out, dir);
    strcat(out, rest);
    n = strlen(out);
    while (n && out[n - 1] == '\\') out[--n] = 0;
    return 1;
}

static void io_done(u32 io, u32 status, u32 information)
{
    if (io) { wr32(io, status); wr32(io + 4, information); }
}

/* Xbox class 5 uses three big-endian words and an ANSI filesystem name. The mounted files keep their console volume type. */
static u32 file_fs_attributes(const XbFile *f, u32 io, u32 rec, u32 room)
{
    const char *name = f->disc ? "GDFX" : "FATX";
    enum { name_size = 4, record_size = 12 + name_size };
    if (room < record_size) return 0xC0000004u;   /* STATUS_INFO_LENGTH_MISMATCH */
    wr32(rec, 0);
    wr32(rec + 4, f->disc ? 255u : 42u);
    wr32(rec + 8, name_size);
    for (u32 i = 0; i < name_size; ++i) wr8(rec + 12 + i, (u8)name[i]);
    io_done(io, 0, record_size);
    return 0;
}

/* With XB_SAMPLE set, every name the game asks for and whether it was there: which file a stalled screen waits for, or looks for and misses */
static void open_log(const char *call, u32 attrs, int found)
{
    static int on = -1;
    char name[MAX_PATH];
    if (on < 0) on = getenv("XB_SAMPLE") != NULL;
    if (!on) return;
    ansi_of(rd32(attrs + 4), name, sizeof name);
    port_log("file: %s %s, %s, frame %u\n", call, name, found ? "there" : "missing", port_vblank_count());
}

static void wr_filetime(u32 p, FILETIME t)
{
    wr32(p, t.dwHighDateTime);
    wr32(p + 4, t.dwLowDateTime);
}

/* Finished reads whose routine has not run yet, on the thread that asked: the console runs them there, at its next alertable wait */
#define APC_MAX 64
static __declspec(thread) struct { u32 routine, context, io; } t_apc[APC_MAX];
static __declspec(thread) unsigned t_apcs;

int xb_apc_run(const TcArgs *a)
{
    if (!t_apcs) return 0;
    while (t_apcs) {        /* a routine may start the next read or enter a nested alertable wait */
        TcArgs n;
        u32 routine = t_apc[0].routine, context = t_apc[0].context, io = t_apc[0].io;
        if (--t_apcs) memmove(t_apc, t_apc + 1, t_apcs * sizeof t_apc[0]);
        memset(&n, 0, sizeof n);
        n.r[0] = context;
        n.r[1] = io;
        n.sp[0] = a->sp[0] - 0x100u;
        (void)tc_call(routine, &n);
    }
    return 1;
}

#include "xb_file_info.h"

int xb_file_import(unsigned ord, const TcArgs *a, u64 *r3)
{
    switch (ord) {
    case 223: {   /* NtOpenFile(HANDLE *out, access, attributes, io status *, share, options): first stop 821b9f40 (FindFirstFile) under 82096fe0, which walks
                   * game:\media\bin. Options 0x4021 are a directory opened for listing */
        char path[MAX_PATH];
        DWORD at;
        int disc = host_path((u32)a->r[2], path, sizeof path);
        at = port_file_attributes(path);
        open_log("open", (u32)a->r[2], at != INVALID_FILE_ATTRIBUTES);
        if (at == INVALID_FILE_ATTRIBUTES) {
            io_done((u32)a->r[3], 0xC0000034u, 0);
            *r3 = XB_STATUS(0xC0000034u);                   /* STATUS_OBJECT_NAME_NOT_FOUND */
            return 1;
        }
        wr32((u32)a->r[0], file_new(path, disc));
        io_done((u32)a->r[3], 0, 1);
        *r3 = 0;
        return 1;
    }
    case 210: {   /* NtCreateFile(HANDLE *out, access, attributes, io status *, allocation, file attributes, share, disposition, options): first stop 821b8588
                   * (CreateFile) under 82096fe0, reading each file game:\\media\\bin holds with access 0x80100080. The package is read-only, so opening what is there
                   * is all the drive does; anything else stops */
        char path[MAX_PATH], name[MAX_PATH], ignored[MAX_PATH];
        static const DWORD how[6] = {CREATE_ALWAYS, OPEN_EXISTING, CREATE_NEW, OPEN_ALWAYS, TRUNCATE_EXISTING, CREATE_ALWAYS};
        u32 disposition = (u32)a->r[7], access = (u32)a->r[1];
        int writes = disposition != 1u || (access & 0x40000002u);
        HANDLE h;
        u32 g;
        int existed, disc;
        ansi_of(rd32((u32)a->r[2] + 4), name, sizeof name);
        if (!_strnicmp(name, "\\Device\\Harddisk0\\", 18)) {   /* the port is a console with no hard disk: Too Human, first stop 82a70748 (XMountUtilityDrive) opening
                                                                * \Device\Harddisk0\partition0 to read and write; its caller 82810710 goes on without the utility drive */
            io_done((u32)a->r[3], 0xC0000034u, 0);
            *r3 = XB_STATUS(0xC0000034u);
            return 1;
        }
#ifdef XB_UNMOUNTED_RELATIVE
        if (writes && (!strchr(name, ':') || !_strnicmp(name, "game:", 5))) {
            u32 error = strchr(name, ':') ? 0xC0000022u : 0xC0000034u;
            open_log("denied", (u32)a->r[2], 0);
            io_done((u32)a->r[3], error, 0);
            *r3 = XB_STATUS(error);
            return 1;
        }
#endif
        if (disposition > 5u || (writes && !xb_content_path(name, ignored, sizeof ignored))) xb_stop("file_write", "a file written outside saved content", disposition);
        disc = host_path((u32)a->r[2], path, sizeof path);
        if (!writes) {   /* a folder opened through NtCreateFile (Soulcalibur IV, under 823c2108, D:\cdata and each folder its listing of D:\ names): the host's
                          * CreateFile opens no folder without backup semantics, so it is the path-only handle NtOpenFile (223) gives; options 0x40 (not a folder) refuse it */
            DWORD at = port_file_attributes(path);
            if (at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY)) {
                u32 refuse = ((u32)a->r[8] & 0x40u) ? 0xC00000BAu : 0;   /* STATUS_FILE_IS_A_DIRECTORY */
                open_log("create", (u32)a->r[2], 1);
                if (!refuse) wr32((u32)a->r[0], file_new(path, disc));
                io_done((u32)a->r[3], refuse, refuse ? 0 : 1);
                *r3 = XB_STATUS(refuse);
                return 1;
            }
        }
        h = port_create_file(path, writes ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ, FILE_SHARE_READ, NULL, how[disposition], FILE_ATTRIBUTE_NORMAL, NULL);
        existed = GetLastError() == ERROR_ALREADY_EXISTS;   /* CREATE_ALWAYS and OPEN_ALWAYS say so when the file was there */
        open_log("create", (u32)a->r[2], h != INVALID_HANDLE_VALUE);
        if (h == INVALID_HANDLE_VALUE) {
            io_done((u32)a->r[3], 0xC0000034u, 0);
            *r3 = XB_STATUS(0xC0000034u);
            return 1;
        }
        {   /* a movie or a stereo-folder sound (the data folder's root .xma, its music) opened, with the time since the first file: which one plays when */
            static ULONGLONG t0;
            size_t len = strlen(name);
            const char *base = strrchr(name, '\\');
            if (!t0) t0 = GetTickCount64();
            if (len > 4 && (!_stricmp(name + len - 4, ".wmv") || (!_stricmp(name + len - 4, ".xma") && base && !_strnicmp(name, "game:\\", 6) && base == name + 5)))
                port_log("file: %s opened at %.1f s, frame %u\n", name, (GetTickCount64() - t0) / 1000.0, port_vblank_count());
        }
        xb_flow_file(name);
        g = file_new(path, disc);
        file_of(g)->h = h;
        wr32((u32)a->r[0], g);
        {   /* the status's Information, as NT gives it (XAPI's CreateFile sets ERROR_ALREADY_EXISTS from it): superseded 0, opened 1, created 2, overwritten 3 */
            static const u32 had[6] = {0, 1, 2, 1, 3, 3}, fresh[6] = {2, 1, 2, 2, 3, 2};
            io_done((u32)a->r[3], 0, existed || disposition == 1u || disposition == 4u ? had[disposition] : fresh[disposition]);
        }
        *r3 = 0;
        return 1;
    }
    case 255: {   /* NtWriteFile(file, event, routine, context, io status *, buffer, length, u64 *offset): the pair of 240: every write finishes before the call returns */
        XbFile *f = file_of((u32)a->r[0]);
        u32 buf = (u32)a->r[5], len = (u32)a->r[6], off = (u32)a->r[7];
        DWORD put = 0;
        if ((u32)a->r[1] || (u32)a->r[2] || !f->h) xb_stop("file_write", "a write with an event or a routine, or of a directory", (u32)a->r[1]);
        AcquireSRWLockExclusive(&f->at);
        if (off) {
            LARGE_INTEGER at;
            at.QuadPart = (LONGLONG)rd64(off);
            SetFilePointerEx(f->h, at, NULL, FILE_BEGIN);
        }
        if (len && !WriteFile(f->h, tc_base + buf, len, &put, NULL)) xb_stop("file_write", "the host's write failed", GetLastError());
        if (port_save_trace && !f->disc) {
            LARGE_INTEGER zero = {0}, now;
            if (SetFilePointerEx(f->h, zero, &now, FILE_CURRENT))
                SAVE_TRACE("xbox360", "write", xb_trace_member(f->path), MAX_PATH, buf, (u64)now.QuadPart - put, put, "");
        }
        ReleaseSRWLockExclusive(&f->at);
        io_done((u32)a->r[4], 0, put);
        *r3 = 0;
        return 1;
    }
    case 240: {   /* NtReadFile(file, event, routine, context, io status *, buffer, length, u64 *offset): first stop 821b8408 (ReadFile) under 82096fe0, no event. Every read
                   * finishes before the call returns. At the end of the file, the kernel's error. An event is written when a stop passes one. A routine (first: Too Human's
                   * 82a6edc8, ReadFileEx, 82a71529: the low bit is a flag) runs at this thread's next alertable wait, as on the console. An event (first: Too Human's
                   * render thread at 82a6f128 under 82c3c7c8, 128 KB reads of a stream) is set when the read is done and its status written, so a wait on it
                   * returns at once */
        XbFile *f = file_of((u32)a->r[0]);
        u32 buf = (u32)a->r[5], len = (u32)a->r[6], off = (u32)a->r[7];
        DWORD got = 0;
        BOOL ok = TRUE;
        if (!f->h) xb_stop("file_read", "a read of a directory", (u32)a->r[1]);
        if (!TryAcquireSRWLockExclusive(&f->at)) {
            static volatile LONG logged;
            if (!InterlockedExchange(&logged, 1)) port_log("file %s: two threads read it at once, one waits for the other's seek and read\n", f->path);
            AcquireSRWLockExclusive(&f->at);
        }
        if (off) {
            LARGE_INTEGER at;
            at.QuadPart = (LONGLONG)rd64(off);
            SetFilePointerEx(f->h, at, NULL, FILE_BEGIN);
        }
        if (len) xb_mem_host_write(buf, len, 1), ok = ReadFile(f->h, tc_base + buf, len, &got, NULL), xb_mem_host_write(buf, len, 0);
        if (ok && got) {
            LARGE_INTEGER zero, now;
            unsigned k = (unsigned)(InterlockedIncrement(&s_read_n) - 1) & (READ_RING - 1);
            zero.QuadPart = 0;
            SetFilePointerEx(f->h, zero, &now, FILE_CURRENT);
            s_reads[k].buf = buf, s_reads[k].len = got, s_reads[k].file = (u32)(f - s_files), s_reads[k].at = (u64)now.QuadPart - got;
            if (port_save_trace && !f->disc) SAVE_TRACE("xbox360", "read", xb_trace_member(f->path), MAX_PATH, buf, (u64)now.QuadPart - got, got, "");
            if (!f->disc && getenv("XB_SAMPLE"))
                port_log("content read %lu bytes at %llu from %s\n", got, (u64)now.QuadPart - got, f->path);
        }
        ReleaseSRWLockExclusive(&f->at);
        if (!ok) xb_stop("file_read", "the host's read failed", GetLastError());
        if (len && !got) {
            io_done((u32)a->r[4], 0xC0000011u, 0);
            if ((u32)a->r[1]) xb_token_set_event((u32)a->r[1]);
            *r3 = XB_STATUS(0xC0000011u);                   /* STATUS_END_OF_FILE */
            return 1;
        }
        io_done((u32)a->r[4], 0, got);
        if ((u32)a->r[1]) xb_token_set_event((u32)a->r[1]);
        if ((u32)a->r[2]) {
            if (t_apcs == APC_MAX) xb_stop("file_read", "too many reads waiting for an alertable wait", t_apcs);
            t_apc[t_apcs].routine = (u32)a->r[2] & ~1u;
            t_apc[t_apcs].context = (u32)a->r[3];
            t_apc[t_apcs].io = (u32)a->r[4];
            t_apcs++;
        }
        *r3 = 0;
        return 1;
    }
    case 228: {   /* NtQueryDirectoryFile(file, event, routine, context, io status *, record *, room, u16/u32 pattern string *, restart): first stop 821b9f40, from
                   * 824b0894 in the table at 824b087c. One entry for each call, as 821ba340 reads one: next offset, index, four times, size, allocated, attributes,
                   * name length, name. The console lists a package in its table's order, which is sorted by name; the host's file system lists the same way */
        XbFile *f = file_of((u32)a->r[0]);
        u32 rec = (u32)a->r[5], room = (u32)a->r[6], io = (u32)a->r[4], i, n;
        WIN32_FIND_DATAA d;
        int ok;
        do {
            if (!f->started) {
                char pat[MAX_PATH], full[MAX_PATH * 2];
                pat[0] = 0;
                if ((u32)a->r[7]) ansi_of((u32)a->r[7], pat, sizeof pat);
                strcpy(full, f->path);
                strcat(full, "\\");
                strcat(full, pat[0] ? pat : "*");
                f->find = port_find_first_file(full, &d);
                f->started = 1;
                ok = f->find != INVALID_HANDLE_VALUE;
            } else {
                ok = f->find != INVALID_HANDLE_VALUE && port_find_next_file(f->find, &d);
            }
        } while (ok && (!strcmp(d.cFileName, ".") || !strcmp(d.cFileName, "..")));
        if (!ok) {   /* STATUS_NO_MORE_FILES after an entry; STATUS_NO_SUCH_FILE when the first query finds none, as the console's file system answers */
            u32 st = f->listed ? 0x80000006u : 0xC000000Fu;
            io_done(io, st, 0);
            *r3 = XB_STATUS(st);
            return 1;
        }
        f->listed = 1;
        n = (u32)strlen(d.cFileName);
        if (0x40u + n > room) xb_stop("file_record", "a directory record longer than the caller's room", n);
        wr32(rec, 0);
        wr32(rec + 4, 0);
        wr_filetime(rec + 8, d.ftCreationTime);
        wr_filetime(rec + 16, d.ftLastAccessTime);
        wr_filetime(rec + 24, d.ftLastWriteTime);
        wr_filetime(rec + 32, d.ftLastWriteTime);
        wr32(rec + 40, d.nFileSizeHigh);
        wr32(rec + 44, d.nFileSizeLow);
        wr32(rec + 48, d.nFileSizeHigh);
        wr32(rec + 52, d.nFileSizeLow);
        wr32(rec + 56, d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL);
        wr32(rec + 60, n);
        for (i = 0; i < n; i++) wr8(rec + 64 + i, (u8)d.cFileName[i]);
        io_done(io, 0, 0x40u + n);
        *r3 = 0;
        return 1;
    }
    case 207: {   /* NtClose(handle): first stop 821b9f40. A kernel handle is not a file: xb_imports.c answers that */
        u32 g = (u32)a->r[0];
        XbFile *f;
        if (g == 0xffffffffu) { *r3 = XB_STATUS(0xc0000008u); return 1; }  /* STATUS_INVALID_HANDLE */
        if (g < FILE_BASE) return 0;
        f = file_of(g);
        if (f->find != INVALID_HANDLE_VALUE) FindClose(f->find);
        if (f->h) CloseHandle(f->h), xb_flow_close(f->path);
        f->used = 0;
        *r3 = 0;
        return 1;
    }
    }
    return file_info(ord, a, r3);
}
