/* The console's saved content on the host's file system. A content package is a folder under XB_SAVE_DIR (else "save" beside the
 * program), named by its XCONTENT_DATA's file name and holding that record in a file of its own so a list can give it back. While a
 * package is open its root name ("SAVEDRIVE") is a drive for xb_file.c's paths. */
#include "save_trace.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "xb_net.h"
#include "xb_game.h"
#include "path_utf8.h"

#define CONTENT_DATA_SIZE 0x134u   /* XCONTENT_DATA: the game steps a list by it (8209bd10) */
#define CONTENT_NAME 0x108u        /* its file name, 42 characters */
#define RECORD_NAME "_xcontent"
#define ERR_PENDING 0x3E5u
#define ERR_PATH_NOT_FOUND 3u
#define ERR_ALREADY_EXISTS 183u
#define ERR_NO_MORE_FILES 0x12u

typedef struct { char root[64]; char dir[MAX_PATH]; } Mount;
static Mount s_mounts[8];
static SRWLOCK s_lock = SRWLOCK_INIT;

void xb_save_dir(char *out, unsigned room)
{
    const char *d = getenv("XB_SAVE_DIR");
    if (!d) d = host_arg("--save-dir");
    if (d) {
        strcpy_s(out, room, d);
    } else {
        char *slash;
        port_module_file_name(NULL, out, room);
        slash = strrchr(out, '\\');
        strcpy_s(slash ? slash + 1 : out, room - (unsigned)(slash ? slash + 1 - out : 0), "save");
    }
    port_create_directory(out, NULL);
}

static void guest_text(u32 at, char *out, unsigned room)
{
    unsigned i;
    for (i = 0; i + 1 < room && rd8(at + i); i++) out[i] = (char)rd8(at + i);
    out[i] = 0;
}

static void package_dir(u32 data, char *out, unsigned room)
{
    char name[43];
    size_t n;
    guest_text(data + CONTENT_NAME, name, sizeof name);
    if (!name[0] || strpbrk(name, "\\/:*?\"<>|") || strstr(name, "..")) xb_stop("bad_path", "a content package name the host cannot hold", data);
    xb_save_dir(out, room);
    n = strlen(out);
    if (n + 1 + strlen(name) >= room) xb_stop("bad_path", "a path longer than the host's", data);
    out[n] = '\\';
    strcpy(out + n + 1, name);
}

/* The overlapped block of a call that finishes at once: +0 the result the game's check watches (0x3e5 until done), +4 what it returned, +0xc an event to set
 * (82090c00 passes one), +0x18 the extended error (821b8780), which the console gives as an HRESULT: a Win32 error is 0x8007xxxx there, so a caller
 * that tests its sign sees the failure (Too Human read an empty session search as a found one). error is a Win32 code, or an HRESULT, whose
 * result word is then ERROR_FUNCTION_FAILED. A routine is written when a stop passes one */
u32 xb_overlapped_finish(u32 overlapped, u32 error, u32 information)
{
    if (!overlapped) return error;
    if (rd32(overlapped + 0x10)) xb_stop("content", "an overlapped call with a routine", overlapped);
    wr32(overlapped + 4, information);
    wr32(overlapped + 0x18, !error || (error & 0x80000000u) ? error : 0x80070000u | (error & 0xFFFFu));
    wr32(overlapped, error & 0x80000000u ? 0x65Bu : error);
    if (rd32(overlapped + 0xC)) xb_token_set_event(rd32(overlapped + 0xC));
    return ERR_PENDING;
}

/* name is a game path: on an open package's drive, its host path */
int xb_content_path(const char *name, char *out, unsigned room)
{
    const char *colon = strchr(name, ':');
    size_t n = colon ? (size_t)(colon - name) : 0;
    unsigned i;
    int found = 0;
    if (!n) return 0;
    AcquireSRWLockShared(&s_lock);
    for (i = 0; i < sizeof s_mounts / sizeof *s_mounts && !found; i++) {
        if (s_mounts[i].root[0] && strlen(s_mounts[i].root) == n && !_strnicmp(s_mounts[i].root, name, n)) {
            if (strlen(s_mounts[i].dir) + strlen(colon + 1) + 1 >= room) xb_stop("bad_path", "a path longer than the host's", 0);
            strcpy(out, s_mounts[i].dir);
            strcat(out, colon + 1);
            found = 1;
        }
    }
    ReleaseSRWLockShared(&s_lock);
    return found;
}

/* Strip the machine-specific save root, retaining the package and member. */
const char *xb_trace_member(const char *path)
{
    const char *result = strrchr(path, '\\');
    result = result ? result + 1 : path;
    AcquireSRWLockShared(&s_lock);
    for (unsigned i = 0; i < 8; i++) {
        const char *dir = s_mounts[i].dir;
        size_t n = strlen(dir);
        if (n && !_strnicmp(dir, path, n) && (path[n] == '\\' || path[n] == '/')) {
            result = path + (strrchr(dir, '\\') + 1 - dir);
            break;
        }
    }
    ReleaseSRWLockShared(&s_lock);
    return result;
}

static void mount(const char *root, const char *dir)
{
    unsigned i, free_at = 8;
    AcquireSRWLockExclusive(&s_lock);
    for (i = 0; i < 8; i++) {
        if (!_stricmp(s_mounts[i].root, root)) free_at = i;
        else if (!s_mounts[i].root[0] && free_at == 8) free_at = i;
    }
    if (free_at == 8) xb_stop("content", "more content packages open than the port holds", 8);
    strcpy_s(s_mounts[free_at].root, sizeof s_mounts[free_at].root, root);
    strcpy_s(s_mounts[free_at].dir, sizeof s_mounts[free_at].dir, dir);
    ReleaseSRWLockExclusive(&s_lock);
}

static int unmount(const char *root)
{
    unsigned i;
    int found = 0;
    AcquireSRWLockExclusive(&s_lock);
    for (i = 0; i < 8; i++) {
        if (!s_mounts[i].root[0] || _stricmp(s_mounts[i].root, root)) continue;
        s_mounts[i].root[0] = 0;
        found = 1;
        break;
    }
    ReleaseSRWLockExclusive(&s_lock);
    return found;
}

static void write_record(const char *dir, u32 data)
{
    char path[MAX_PATH];
    HANDLE h;
    DWORD put;
    strcpy_s(path, sizeof path, dir);
    strcat_s(path, sizeof path, "\\" RECORD_NAME);
    h = port_create_file(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) xb_stop("content", "the host could not write a package's record", GetLastError());
    WriteFile(h, tc_base + data, CONTENT_DATA_SIZE, &put, NULL);
    CloseHandle(h);
}

/* The list the last XamContentCreateEnumerator asked for. The game reads one at a time, and 8209bd10 leaves an empty one unclosed; reading an older one stops */
static u32 s_list_token, s_list_type, s_list_room_items;
static HANDLE s_list_find = INVALID_HANDLE_VALUE;

static int next_package(u32 out)
{
    char pattern[MAX_PATH], path[MAX_PATH];
    WIN32_FIND_DATAA fd;
    for (;;) {
        HANDLE h;
        u8 record[CONTENT_DATA_SIZE];
        DWORD got = 0;
        if (s_list_find == INVALID_HANDLE_VALUE) {
            xb_save_dir(pattern, sizeof pattern);
            strcat_s(pattern, sizeof pattern, "\\*");
            s_list_find = port_find_first_file(pattern, &fd);
            if (s_list_find == INVALID_HANDLE_VALUE) return 0;
        } else if (!port_find_next_file(s_list_find, &fd)) {
            return 0;
        }
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
        xb_save_dir(path, sizeof path);
        strcat_s(path, sizeof path, "\\");
        strcat_s(path, sizeof path, fd.cFileName);
        strcat_s(path, sizeof path, "\\" RECORD_NAME);
        h = port_create_file(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        if (!ReadFile(h, record, sizeof record, &got, NULL)) got = 0;
        CloseHandle(h);
        /* A rejected package must not overwrite a guest slot, even at end of list. */
        if (got != sizeof record || ((u32)record[4] << 24 | (u32)record[5] << 16 |
                                   (u32)record[6] << 8 | record[7]) != s_list_type) continue;
        memcpy(tc_base + out, record, sizeof record);
        if (getenv("XB_SAMPLE")) port_log("content enumerated type %u: %s\n", s_list_type, fd.cFileName);
        return 1;
    }
}

/* Local title settings use up to 32 XUSER_PROFILE_SETTING records, as in
 * XamUserReadProfileSettings. Each binary title slot holds up to 1000 bytes. */
typedef struct { u32 key, data, length; } ProfileSlot;

static int profile_record(u32 entry, ProfileSlot *slot, int write)
{
    slot->key = rd32(entry + 16);
    slot->data = rd32(entry + 36);
    slot->length = rd32(entry + 32);
    return slot->key >= 0x63e83ffdu && slot->key <= 0x63e83fffu && rd8(entry + 24) == 6 &&
           slot->data && slot->length <= 1000 && xb_mem_readable(slot->data, write ? slot->length : 1000);
}

static u32 profile_blob(const ProfileSlot *slot, u32 read_entry)
{
    char path[512], leaf[32];
    DWORD n = 0, status = 0;
    u32 key = slot->key, p = slot->data, len = slot->length;
    int write = !read_entry;
    xb_save_dir(path, sizeof path);
    sprintf_s(leaf, sizeof leaf, "\\profile-%08x.bin", key);
    if (strcat_s(path, sizeof path, leaf)) return ERROR_INVALID_NAME;
    HANDLE h = port_create_file(path, write ? GENERIC_WRITE : GENERIC_READ, FILE_SHARE_READ, NULL,
                              write ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    if (write) {
        if (!WriteFile(h, tc_base + p, len, &n, NULL) || n != len) status = ERROR_WRITE_FAULT;
    } else {
        xb_mem_host_write(p, 1000, 1);
        if (ReadFile(h, tc_base + p, 1000, &n, NULL)) {
            wr32(read_entry, 2);
            wr32(read_entry + 32, n);
        }
        xb_mem_host_write(p, 1000, 0);
    }
    CloseHandle(h);
    return status;
}

static u32 write_profile(const TcArgs *a)
{
    ProfileSlot slots[32];
    u32 count = (u32)a->r[2], entries = (u32)a->r[3], ov = (u32)a->r[4], status = 0;
    if (ov && !xb_mem_readable(ov, 28)) return ERROR_INVALID_PARAMETER;
    if (ov && rd32(ov + 16)) return ERROR_NOT_SUPPORTED; /* No completion routine queue. */
    if ((u32)a->r[0] || (u32)a->r[1] || !count || count > _countof(slots) || !entries || !xb_mem_readable(entries, count * 40))
        status = ERROR_INVALID_PARAMETER;
    /* Validate the entire request before truncating any existing profile file. */
    for (u32 i = 0; !status && i < count; ++i)
        if (!profile_record(entries + 40 * i, &slots[i], 1)) status = ERROR_INVALID_PARAMETER;
    for (u32 i = 0; !status && i < count; ++i)
        status = profile_blob(&slots[i], 0);
    return xb_overlapped_finish(ov, status, 0);
}

/* Called after XAM has sized and initialized the local user's output records. */
void xb_profile_load(u32 entry)
{
    ProfileSlot slot;
    if (profile_record(entry, &slot, 0)) (void)profile_blob(&slot, entry);
}

int xb_content_import(unsigned ord, const TcArgs *a, u64 *r3)
{
    switch (ord) {
    case 538: /* XamUserWriteProfileSettings(title, user, count, entries, overlapped) */
        *r3 = write_profile(a);
        return 1;
    case 600:     /* XamContentCreate takes the overlapped in r9, without cache or size arguments (Full Auto, 82337c10). */
    case 601: {   /* XamContentCreateEx adds cache size and content size before the overlapped on the stack.
                   * The flag low bits: 1 create new, 2 create always, 3 open existing, 4 open always, 5 truncate. Disposition 2 made, 1 opened. */
        char root[64], dir[MAX_PATH];
        u32 how = (u32)a->r[3] & 0xF, error = 0, disposition = 1;
        u32 overlapped = (u32)(ord == 600 ? a->r[6] : a->s[0]);
        DWORD at;
        int exists;
        guest_text((u32)a->r[1], root, sizeof root);
        package_dir((u32)a->r[2], dir, sizeof dir);
        at = port_file_attributes(dir);
        exists = at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY);
        if (how < 1 || how > 5) xb_stop("content", "a content disposition not written", how);
        if (how == 1 && exists) error = ERR_ALREADY_EXISTS;
        else if ((how == 3 || how == 5) && !exists) error = ERR_PATH_NOT_FOUND;
        if (!error) {
            if (!exists) {
                if (!port_create_directory(dir, NULL)) xb_stop("content", "the host could not make a package's folder", GetLastError());
                disposition = 2;
            }
            if (!exists || how == 2 || how == 5) write_record(dir, (u32)a->r[2]);
            mount(root, dir);
            if (port_save_trace) {
                char alias[6 * sizeof root + 1];
                save_trace_quote(alias, root, sizeof root);
                SAVE_TRACE("xbox360", "mount", strrchr(dir, '\\') + 1, 42, (u32)a->r[2], 0, CONTENT_DATA_SIZE,
                           "\"alias\":\"%s\",\"type\":%u,\"disposition\":%u", alias, rd32((u32)a->r[2] + 4), disposition);
            }
            if ((u32)a->r[4]) wr32((u32)a->r[4], disposition);
            if ((u32)a->r[5]) wr32((u32)a->r[5], 0);
        }
        port_log("content \"%s\" as %s, flags %x: error %u, disposition %u\n", dir, root, (u32)a->r[3], error, disposition);
        *r3 = xb_overlapped_finish(overlapped, error, disposition);
        return 1;
    }
    case 602: {   /* XamContentClose(root name, overlapped) */
        char root[64];
        guest_text((u32)a->r[0], root, sizeof root);
        /* Reject a missing root before accepting I/O. A second close after enumeration
         * can pass the enumeration context instead of a fresh overlapped block. */
        if (!unmount(root)) {
            port_log("content close %s: no open root\n", root);
            *r3 = ERROR_FILE_NOT_FOUND;
            return 1;
        }
        *r3 = xb_overlapped_finish((u32)a->r[1], 0, 0);
        return 1;
    }
    case 615: {   /* XamContentFlush(root name, overlapped): Too Human, first stop 8312eb8c on B out of the main menu's Options (MAGNUS mn15a), its settings written.
                   * The console commits a package's cached writes to the device. The kit's package files are host files, written through as the game
                   * writes them and kept by the host, so nothing is held back: done, no error */
        char root[64];
        static int told;
        guest_text((u32)a->r[0], root, sizeof root);
        if (told++ < 8) port_log("import xam#615 XamContentFlush %s: the package's files are host files, nothing held back\n", root);
        *r3 = xb_overlapped_finish((u32)a->r[1], 0, 0);
        return 1;
    }
    case 603: {   /* XamContentDelete(user, XCONTENT_DATA *, overlapped): the package's files, then its folder */
        char dir[MAX_PATH], path[MAX_PATH];
        WIN32_FIND_DATAA fd;
        HANDLE f;
        package_dir((u32)a->r[1], dir, sizeof dir);
        strcpy_s(path, sizeof path, dir);
        strcat_s(path, sizeof path, "\\*");
        f = port_find_first_file(path, &fd);
        if (f != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                strcpy_s(path, sizeof path, dir);
                strcat_s(path, sizeof path, "\\");
                strcat_s(path, sizeof path, fd.cFileName);
                port_delete_file(path);
            } while (port_find_next_file(f, &fd));
            FindClose(f);
        }
        *r3 = xb_overlapped_finish((u32)a->r[2], port_remove_directory(dir) ? 0 : ERR_PATH_NOT_FOUND, 0);
        return 1;
    }
    case 610:     /* XamContentGetCreator(user, XCONTENT_DATA *, u32 *is creator, u64 *xuid, overlapped): first stop 821b8328 under 82091b08, is this save the player's.
                   * The one local profile (the xuid 522 and 551 give) made every package there is */
        if ((u32)a->r[2]) wr32((u32)a->r[2], 1);
        if ((u32)a->r[3]) wr64((u32)a->r[3], 0xE000000000000001ull);
        *r3 = xb_overlapped_finish((u32)a->r[4], 0, 0);
        return 1;
    case 608:     /* XamContentSetThumbnail(user, XCONTENT_DATA *, image, bytes, overlapped): first stop 823290e4, the first press on the title with no save yet.
                   * The dashboard shows that picture and nothing here does */
        *r3 = xb_overlapped_finish((u32)a->r[4], 0, 0);
        return 1;
    case 604:     /* XamContentCreateEnumerator(user, device, type, flags, items, u32 *size, HANDLE *): first stop 821b8338 under 8209bd10, the title looking for saved content,
                   * 5 items of type 2; any non-zero answer is its error screen (820a2010 0x25). A token */
        if (s_list_find != INVALID_HANDLE_VALUE) FindClose(s_list_find);
        s_list_token = xb_token_new();
        s_list_type = (u32)a->r[2];
        if (getenv("XB_SAMPLE")) port_log("content enumerator type %u, device %u\n", s_list_type, (u32)a->r[1]);
        s_list_room_items = (u32)a->r[4];
        s_list_find = INVALID_HANDLE_VALUE;
        if ((u32)a->r[5]) wr32((u32)a->r[5], (u32)a->r[4] * CONTENT_DATA_SIZE);
        wr32((u32)a->r[6], s_list_token);
        *r3 = 0;
        return 1;
    case 613:   /* XamContentGetDeviceState(device, overlapped): the storage selector exposes device 1. */
        *r3 = xb_overlapped_finish((u32)a->r[1], (u32)a->r[0] == 1 ? 0 : ERROR_DEVICE_NOT_CONNECTED, 0);
        return 1;
    case 592: {   /* XamEnumerate(handle, flags, buffer, size, u32 *count, overlapped): what the list has left. Nothing left is 0x12, the game's normal end of a list */
        u32 n = 0, room = (u32)a->r[3] / CONTENT_DATA_SIZE;
        if ((u32)a->r[0] != s_list_token) xb_stop("content", "a list that is not the content list", (u32)a->r[0]);
        if (room > s_list_room_items) room = s_list_room_items;
        while (n < room && next_package((u32)a->r[2] + n * CONTENT_DATA_SIZE)) n++;
        if ((u32)a->r[4]) wr32((u32)a->r[4], n);
        *r3 = xb_overlapped_finish((u32)a->r[5], n ? 0 : ERR_NO_MORE_FILES, n);
        return 1;
    }
    }
    return 0;
}

/* NtClose of the list's token: its host search ends with it */
void xb_content_token_closed(u32 token)
{
    if (token != s_list_token) return;
    if (s_list_find != INVALID_HANDLE_VALUE) FindClose(s_list_find);
    s_list_find = INVALID_HANDLE_VALUE;
    s_list_token = 0;
}
