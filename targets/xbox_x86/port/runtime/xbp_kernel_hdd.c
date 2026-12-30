/* The Xbox hard disk over a host folder: "\Device\Harddisk0\partitionN\x" is <hdd>\partitionN\x, where <hdd> is
 * <--save-dir>\hdd, or the "hdd" folder beside the run's log without one (xbp_hdd_root.h; partition1 is E:, the title's saves and data; 2 is C:; 3 to 5 are the X:, Y: and
 * Z: caches). Files and folders are real host ones, so a save outlives the run; the volume answers the console's
 * 16 KB clusters (XapiValidateDiskPartition checks them). A partition opened without a path is its raw device, a
 * host file <hdd>\partitionN.raw that reads zeros past its end (partition0 holds the cache partitions' table that
 * XMountUtilityDrive reads and writes; a cache partition is formatted through it). xbp_kernel_io.c sends a path or an
 * object here when it is on the hard disk. */
#include "save_trace.h"
#include <windows.h>
#include <string.h>
#include "xbp.h"
#include "xbp_late.h"
#include "base.h"
#include "host.h"
#include "xbp_hook.h"
#include "xbp_rewind_internal.h"
#include "xbp_hdd_root.h"
#define SLOTS 256u
static HANDLE s_file[SLOTS], s_find[SLOTS];
static u8 s_delete[SLOTS];
static char s_root[MAX_PATH], s_mask[SLOTS][64];
static u32 s_opens, s_creates, s_writes;
static u64 s_written;
static const char k_prefix[] = "\\Device\\Harddisk0\\partition";
int xbp_hdd_path(const char *full) { return !_strnicmp(full, k_prefix, sizeof k_prefix - 1u); }

/* Select the whole disk before the first guest access, including raw devices
 * and caches. Never import a retail tree or switch back under open handles. */
static int isolated;
static int directory(const char *path)
{
    if (!CreateDirectoryA(path, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    DWORD attr = GetFileAttributesA(path);
    return (attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY;
}

int xbp_hdd_isolate(const char *profile)
{
    char root[MAX_PATH], path[MAX_PATH];
    if (s_root[0] || !profile || strlen(profile) != 64 || strspn(profile, "0123456789abcdef") != 64) return 0;
    int n = snprintf(root, sizeof root, "%s\\profiles", host_data_folder());
    if (n < 0 || n + 65 + 16 >= MAX_PATH || !directory(root)) return 0;
    strcat_s(root, sizeof root, "\\");
    strcat_s(root, sizeof root, profile);
    if (!directory(root)) return 0;
    sprintf_s(path, sizeof path, "%s\\partition1", root);
    if (!directory(path)) return 0;
    sprintf_s(path, sizeof path, "%s\\partition1\\probe.tmp", root);
    HANDLE f = CreateFileA(path, GENERIC_WRITE | DELETE, 0, NULL, CREATE_NEW, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    CloseHandle(f);
    strcpy_s(s_root, sizeof s_root, root);
    isolated = 1;
    port_log("hdd: isolated profile %s\n", profile);
    return 1;
}

/* Switch only after restoring boot, when no title handles are live. */
void xbp_io_new_disk(int private_disk);
int xbp_net_disk(const char *profile)
{
    static char local[MAX_PATH];
    static int prior;
    xbp_io_new_disk(profile != NULL);
    if (profile) {
        strcpy_s(local, sizeof local, s_root);
        prior = isolated;
        s_root[0] = 0;
        if (xbp_hdd_isolate(profile)) return 1;
    }
    strcpy_s(s_root, sizeof s_root, local); isolated = prior;
    return !profile;
}
/* Do not follow a junction or parent component out of the profile. */
static void check_profile(char *path)
{
    char *part = path + strlen(s_root) + 1;
    for (; *part;) {
        char *end = strchr(part, '\\');
        if (end) *end = 0;
        size_t n = strlen(part);
        DWORD attr = GetFileAttributesA(path);
        if (!n || part[n - 1] == '.' || part[n - 1] == ' ' || strchr(part, ':') ||
            (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT)))
            xbp_stop("hdd", "invalid profile path", 0);
        if (!end) break;
        *end = '\\';
        part = end + 1;
    }
}

static void host(const char *full, char *out, u32 cap)
{
    if (!s_root[0]) hdd_root(s_root, sizeof s_root);
    if (isolated && (full[sizeof k_prefix - 1u] < '0' || full[sizeof k_prefix - 1u] > '5' ||
        strlen(s_root) + strlen(full + sizeof k_prefix - 1u) + 15 >= MAX_PATH))
        xbp_stop("hdd", "invalid isolated partition path", 0);
    sprintf_s(out, cap, "%s\\partition%c", s_root, full[sizeof k_prefix - 1u]);
    if (!xbp_state_loading) CreateDirectoryA(out, NULL);
    sprintf_s(out, cap, "%s\\partition%s", s_root, full + sizeof k_prefix - 1u);
    for (char *q = out; *q; q++)
        if (*q == '/') *q = '\\';
    if (isolated) check_profile(out);
}

#include "xbp_hdd_rebuild.h" /* and xbp_rewind_hdd.h */

static u32 status(DWORD e)
{
    if (e == ERROR_FILE_NOT_FOUND) return 0xC0000034u;                      /* OBJECT_NAME_NOT_FOUND */
    if (e == ERROR_PATH_NOT_FOUND) return 0xC000003Au;                      /* OBJECT_PATH_NOT_FOUND */
    if (e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS) return 0xC0000035u; /* OBJECT_NAME_COLLISION */
    if (e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION) return 0xC0000022u;
    if (e == ERROR_DIR_NOT_EMPTY) return 0xC0000101u;
    return 0xC0000001u;
}

static u32 fail(u32 iosb, u32 st)
{
    if (iosb) wr32(iosb, st), wr32(iosb + 4u, 0);
    return st;
}

/* NtCreateFile / NtOpenFile: disposition 0 supersede, 1 open, 2 create, 3 open-if, 4 overwrite, 5 overwrite-if;
 * option 1 a directory, 0x40 not a directory. */
u32 xbp_hdd_open(const char *full, u32 access, u32 ph, u32 iosb, u32 disp, u32 opts)
{
    static const DWORD how[6] = {CREATE_ALWAYS, OPEN_EXISTING, CREATE_NEW, OPEN_ALWAYS, TRUNCATE_EXISTING, CREATE_ALWAYS};
    char p[MAX_PATH + 64];
    DWORD at;
    u32 h, slot, info = 1u; /* FILE_OPENED */
    HANDLE f = INVALID_HANDLE_VALUE;
    host(full, p, sizeof p);
    at = GetFileAttributesA(p);
    DWORD missing = at == INVALID_FILE_ATTRIBUTES ? GetLastError() : 0;
    s_opens++;
    if (!full[sizeof k_prefix] && full[sizeof k_prefix - 1u]) { /* "...partitionN": the raw device */
        strcat_s(p, sizeof p, ".raw");
        if (isolated) check_profile(p);
        at = INVALID_FILE_ATTRIBUTES, disp = 3u, opts = 0x40u;
    }
    for (slot = 1; slot < SLOTS && (s_file[slot] || s_find[slot] || s_mask[slot][0]); slot++) {}
    if (slot == SLOTS) xbp_stop("files", "more than 255 hard disk files open", 0);
    xbp_state_event(&at, sizeof at);
    xbp_state_event(&missing, sizeof missing);
    if (disp > 5u) return fail(iosb, 0xC000000Du);
    if ((opts & 1u) || (at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY) && !(opts & 0x40u))) {
        if (at == INVALID_FILE_ATTRIBUTES) {
            if (disp != 2u && disp != 3u) return fail(iosb, status(missing));
            if (xbp_state_loading) replay_folder(full, p);
            else if (!CreateDirectoryA(p, NULL)) return fail(iosb, status(GetLastError()));
            info = 2u, s_creates++;
        } else if (!(at & FILE_ATTRIBUTE_DIRECTORY)) {
            return fail(iosb, 0xC0000103u); /* NOT_A_DIRECTORY */
        } else if (disp == 2u) {
            return fail(iosb, 0xC0000035u);
        }
        strcpy_s(s_mask[slot], sizeof s_mask[0], "*");
    } else {
        if (at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY)) return fail(iosb, 0xC00000BAu); /* IS_A_DIR */
        if (!xbp_state_loading) f = open_file(p, how[disp]);
        u32 result = f == INVALID_HANDLE_VALUE ? status(GetLastError()) : 0;
        xbp_state_event(&result, sizeof result);
        if (result) return fail(iosb, result);
        if (xbp_state_loading) f = replay_open(full, p, at, how[disp], slot);
        if (at == INVALID_FILE_ATTRIBUTES) info = 2u, s_creates++;
        else if (disp == 0u || disp == 4u || disp == 5u) info = 3u;
        if (f == INVALID_HANDLE_VALUE) s_mask[slot][0] = '#'; /* renamed temp file */
        else s_file[slot] = f;
    }
    writer[slot] = s_file[slot] && !scratch(full) && (access & (GENERIC_WRITE | GENERIC_ALL | DELETE | 6u));
    if (s_mask[slot][0] == '#') writer[slot] = 1; /* must close before returning to play */
    if (writer[slot] || info != 1u) { ++rw_disk_generation; rw_barrier(); }
    h = xbp_obj_new(XBP_OBJ_HFILE, 0);
    xbp_obj(h)->a = slot, xbp_obj(h)->b = !full[sizeof k_prefix], xbp_obj(h)->c = 0, xbp_obj(h)->d = s_mask[slot][0] == '*';
    strcpy_s(xbp_obj(h)->name, sizeof xbp_obj(h)->name, full);
    wr32(ph, h);
    if (iosb) wr32(iosb, 0), wr32(iosb + 4u, info);
    return 0;
}

void xbp_hdd_close(XbpObj *o)
{
    u32 s = o->a < SLOTS ? o->a : 0;
    char p[MAX_PATH + 64];
    writer[s] = 0, find_index[s] = 0;
    if (s_file[s]) CloseHandle(s_file[s]);
    if (s_find[s] && s_find[s] != INVALID_HANDLE_VALUE) FindClose(s_find[s]);
    if (s_delete[s] && !replay_delete(s)) {
        host(o->name, p, sizeof p);
        if (o->d) RemoveDirectoryA(p);
        else DeleteFileA(p);
    }
    s_file[s] = s_find[s] = NULL, s_own[s] = NULL, s_delete[s] = 0, s_mask[s][0] = 0;
}

static u64 where(XbpObj *o, u32 poff)
{
    if (poff && rd32(poff + 4u) != 0xFFFFFFFFu) return (u64)rd32(poff) | (u64)rd32(poff + 4u) << 32;
    return o->c;
}

/* NtReadFile / NtWriteFile(h, event, apc, ctx, iosb, buffer, length, offset) */
u32 xbp_hdd_rw(XbCpu *c, XbpObj *o, int write)
{
    HANDLE f = s_file[o->a < SLOTS ? o->a : 0];
    u32 iosb = KARG(4), buf = KARG(5), len = KARG(6);
    u64 off = where(o, KARG(7));
    LARGE_INTEGER li;
    DWORD got = 0;
    u8 *mem = xbp_ram(buf, len);
    if (!f && (!xbp_state_loading || o->d)) return fail(iosb, 0xC0000010u);
    if (!mem && len) xbp_stop("fault", "a hard disk transfer outside guest RAM", buf);
    li.QuadPart = (LONGLONG)off;
    /* During reconstruction observe the original result, including short
     * reads. Never rewrite the current profile or scratch cache. */
    u32 result = 0;
    u64 xt = xl_io_begin();
    if (!xbp_state_loading) {
        if (write && !protect_write(o, f, li, len)) result = 0xC0000022u;
        else if (!SetFilePointerEx(f, li, NULL, FILE_BEGIN) ||
                 !(write ? WriteFile(f, mem, len, &got, NULL) : ReadFile(f, mem, len, &got, NULL)))
            result = status(GetLastError());
        if (!write && o->b && got < len && !result) memset(mem + got, 0, len - got), got = len;
    }
    if (write) hitch_end(HT_FILE, xt); else xl_read(xt, result ? 0u : got);
    xbp_state_event(&result, sizeof result);
    if (result) return fail(iosb, result);
    xbp_state_event(&got, sizeof got);
    if (got > len) return fail(iosb, 0xC000000Du);
    if (write) replay_write(o->a, off, mem, got);
    else if (got) xbp_dirty(mem, got), xbp_state_event(mem, got);
    if (!write && !got && len) return fail(iosb, 0xC0000011u); /* END_OF_FILE */
    if (port_save_trace && !_strnicmp(o->name + sizeof k_prefix, "\\UDATA\\", 7))
        SAVE_TRACE("xbox", write ? "write" : "read", o->name, 512, buf, off, got, "");
    if (strstr(o->name, "\\UDATA\\") && GetEnvironmentVariableA("XBP_TRACE_SAVES", NULL, 0))
        port_log("save: %s %s at %llu, %lu bytes\n", write ? "write" : "read", o->name,
                 (unsigned long long)off, (unsigned long)got);
    o->c = (u32)(off + got);
    if (write && !xbp_state_loading) s_writes++, s_written += got;
    if (KARG(1)) xbp_event_signal(KARG(1));
    wr32(iosb, 0), wr32(iosb + 4u, got);
    xbp_apc_io(c, iosb);
    return 0;
}

static void times(u32 at, const FILETIME *t3)
{
    /* A restored cache entry gets new NTFS timestamps. Keep this host
     * metadata out of fixed-clock directory listings and guest stacks. */
    const u64 epoch = 125911584000000000ull;
    const FILETIME fixed = {(DWORD)epoch, (DWORD)(epoch >> 32)};
    for (u32 i = 0; i < 4u; i++) {
        const FILETIME *t = xbp_deterministic_clock ? &fixed : &t3[i < 3u ? i : 2u];
        wr32(at + 8u * i, t->dwLowDateTime), wr32(at + 8u * i + 4u, t->dwHighDateTime);
    }
}

static void full_info(u32 info, const WIN32_FILE_ATTRIBUTE_DATA *d)
{
    FILETIME t3[] = {d->ftCreationTime, d->ftLastAccessTime, d->ftLastWriteTime};
    u64 size = (u64)d->nFileSizeLow | (u64)d->nFileSizeHigh << 32;
    u64 alloc = (size + 0x3FFFu) & ~0x3FFFull;
    times(info, t3);
    wr32(info + 32u, (u32)alloc), wr32(info + 36u, (u32)(alloc >> 32));
    wr32(info + 40u, (u32)size), wr32(info + 44u, (u32)(size >> 32));
    wr32(info + 48u, d->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? 0x10u : 0x80u), wr32(info + 52u, 0);
}

u32 xbp_hdd_full_info(const char *full, u32 info)
{
    WIN32_FILE_ATTRIBUTE_DATA d;
    char p[MAX_PATH + 64];
    host(full, p, sizeof p);
    u32 result = GetFileAttributesExA(p, GetFileExInfoStandard, &d) ? 0 : status(GetLastError());
    xbp_state_event(&result, sizeof result);
    if (result) return result;
    xbp_state_event(&d, sizeof d);
    full_info(info, &d);
    return 0;
}

/* NtQueryInformationFile(h, iosb, info, length, class): 4 basic, 5 standard, 14 position, 34 network open */
u32 xbp_hdd_query(XbCpu *c, XbpObj *o)
{
    WIN32_FILE_ATTRIBUTE_DATA d;
    char p[MAX_PATH + 64];
    u32 iosb = KARG(1), info = KARG(2), len = KARG(3), cls = KARG(4), n = 0;
    u64 size, alloc;
    FILETIME t3[3];
    host(o->name, p, sizeof p);
    u32 result = GetFileAttributesExA(p, GetFileExInfoStandard, &d) ? 0 : status(GetLastError());
    xbp_state_event(&result, sizeof result);
    if (result) return fail(iosb, result);
    xbp_state_event(&d, sizeof d);
    size = (u64)d.nFileSizeLow | (u64)d.nFileSizeHigh << 32, alloc = (size + 0x3FFFu) & ~0x3FFFull;
    t3[0] = d.ftCreationTime, t3[1] = d.ftLastAccessTime, t3[2] = d.ftLastWriteTime;
    for (u32 i = 0; i < len && i < 64u; i += 4u) wr32(info + i, 0);
    if (cls == 4u) times(info, t3), wr32(info + 32u, o->d ? 0x10u : 0x80u), n = 40;
    else if (cls == 5u) {
        wr32(info, (u32)alloc), wr32(info + 4u, (u32)(alloc >> 32)), wr32(info + 8u, (u32)size);
        wr32(info + 12u, (u32)(size >> 32)), wr32(info + 16u, 1), wr8(info + 20u, s_delete[o->a % SLOTS]);
        wr8(info + 21u, (u8)o->d), n = 24;
    } else if (cls == 14u) wr32(info, o->c), n = 8;
    else if (cls == 34u) full_info(info, &d), n = 56;
    else {
        port_log("hdd: information class %u not answered\n", cls);
        return fail(iosb, 0xC0000003u);
    }
    wr32(iosb, 0), wr32(iosb + 4u, n);
    return 0;
}

u32 xbp_hdd_rename(XbpObj *o, const char *dest, u32 iosb, int replace)
{
    char src_path[MAX_PATH + 64], dst_path[MAX_PATH + 64];
    size_t prefix = sizeof k_prefix - 1u;
    const char *p;
    if (!xbp_hdd_path(dest) || dest[prefix] != o->name[prefix])
        return fail(iosb, 0xC00000D4u); /* STATUS_NOT_SAME_DEVICE */
    if (o->b || dest[prefix + 1u] != '\\' || strlen(dest) >= sizeof o->name)
        return fail(iosb, 0xC0000033u); /* STATUS_OBJECT_NAME_INVALID */
    for (p = dest + prefix + 2u; *p;) {
        size_t n = strcspn(p, "\\");
        if (!n || p[n - 1u] == '.' || p[n - 1u] == ' ' || strcspn(p, ":*?\"<>|") < n)
            return fail(iosb, 0xC0000033u);
        p += n;
        if (*p) p++;
    }
    if (p[-1] == '\\') return fail(iosb, 0xC0000033u);
    host(o->name, src_path, sizeof src_path);
    host(dest, dst_path, sizeof dst_path);
    if (xbp_state_loading) replay_rename(o->a, src_path, dst_path);
    else if (!MoveFileExA(src_path, dst_path, replace ? MOVEFILE_REPLACE_EXISTING : 0))
        return fail(iosb, status(GetLastError()));
    ++rw_disk_generation;
    rw_barrier();
    strcpy_s(o->name, sizeof o->name, dest);
    return fail(iosb, 0);
}

/* NtSetInformationFile(h, iosb, info, length, class): 13 delete on close, 14 position, 19/20 allocation and end */
u32 xbp_hdd_set(XbCpu *c, XbpObj *o)
{
    HANDLE f = s_file[o->a % SLOTS];
    u32 info = KARG(2), cls = KARG(4);
    LARGE_INTEGER li;
    if (cls == 13u || cls == 20u) { ++rw_disk_generation; rw_barrier(); }
    if (cls == 13u) s_delete[o->a % SLOTS] = (u8)rd8(info);
    else if (cls == 14u) o->c = rd32(info);
    else if (cls == 20u && f && (!xbp_state_loading || s_own[o->a % SLOTS])) {
        li.QuadPart = (LONGLONG)((u64)rd32(info) | (u64)rd32(info + 4u) << 32);
        if (!SetFilePointerEx(f, li, NULL, FILE_BEGIN) || !SetEndOfFile(f)) return fail(KARG(1), status(GetLastError()));
    } else if (cls != 19u) port_log("hdd: set information class %u ignored (%s)\n", cls, o->name);
    wr32(KARG(1), 0), wr32(KARG(1) + 4u, 0);
    return 0;
}

#include "xbp_hdd_list.h"

/* NtQueryVolumeInformationFile class 3, FILE_FS_SIZE_INFORMATION: 16 KB clusters (32 sectors of 512), 4 GB of
 * which 3 GB is free: fixed, so a run's answers never depend on the host disk. */
u32 xbp_hdd_volume(XbCpu *c)
{
    u32 info = KARG(2);
    if (KARG(4) != 3u) return fail(KARG(1), 0xC0000003u);
    wr32(info, 0x40000u), wr32(info + 4u, 0), wr32(info + 8u, 0x30000u), wr32(info + 12u, 0);
    wr32(info + 16u, 32u), wr32(info + 20u, 512u);
    wr32(KARG(1), 0), wr32(KARG(1) + 4u, 24);
    return 0;
}

/* NtDeviceIoControlFile on a hard disk handle: GET_DRIVE_GEOMETRY (512-byte sectors) and GET_PARTITION_INFO, from the
 * retail disk's layout (partition 1 E:, 2 C:, 3 to 5 the caches; 0 the whole 8 GB disk). */
u32 xbp_hdd_ioctl(XbCpu *c, XbpObj *o)
{
    static const u64 start[6] = {0, 0xABE80000ull, 0x8CA80000ull, 0x80000ull, 0x2EE80000ull, 0x5DC80000ull};
    static const u64 len[6] = {0x1DD156000ull, 0x1312D6000ull, 0x1F400000ull, 0x2EE00000ull, 0x2EE00000ull, 0x2EE00000ull};
    u32 code = KARG(5), out = KARG(8), n = KARG(9), iosb = KARG(4), info = 0;
    u32 k = (u32)(o->name[sizeof k_prefix - 1u] - '0') % 6u;
    for (u32 i = 0; i < n && i < 64u; i++) wr8(out + i, 0);
    if (code == 0x70000u && n >= 24u) { /* DISK_GEOMETRY */
        wr32(out, (u32)(len[k] / 512u)), wr32(out + 4u, (u32)(len[k] / 512u >> 32)), wr32(out + 8u, 12u);
        wr32(out + 12u, 1u), wr32(out + 16u, 1u), wr32(out + 20u, 512u), info = 24u;
    } else if (code == 0x74004u && n >= 32u) { /* PARTITION_INFORMATION */
        wr32(out, (u32)start[k]), wr32(out + 4u, (u32)(start[k] >> 32)), wr32(out + 8u, (u32)len[k]);
        wr32(out + 12u, (u32)(len[k] >> 32)), wr32(out + 20u, k), wr8(out + 24u, 0x0Eu), wr8(out + 26u, 1u), info = 32u;
    } else {
        port_log("hdd: device control %08x answered with zeros (%s)\n", code, o->name);
    }
    if (iosb) wr32(iosb, 0), wr32(iosb + 4u, info);
    return 0;
}

void xbp_hdd_report(void)
{
    if (s_opens)
        port_log("hard disk (%s): %u opens, %u created, %u writes, %llu bytes written\n", s_root, s_opens, s_creates,
                 s_writes, (unsigned long long)s_written);
}
