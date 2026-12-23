/* Included from xbp_kernel_hdd.c. File offsets are XbpObj.c. Keep a
 * duplicate of each open file so a close/reuse can't invalidate history.
 * Scratch overwrites and appends are undone in reverse order. Changes to
 * the directory tree and persistent saves always start a new history. */
#include <stdlib.h>
#include "xbp_rewind_internal.h"

typedef struct ScratchWrite {
    struct ScratchWrite *next;
    HANDLE file;
    LARGE_INTEGER offset, length;
    DWORD bytes;
    u8 data[1];
} ScratchWrite;

typedef struct RwDisk {
    HANDLE file[SLOTS];
    char mask[SLOTS][64];
    u32 index[SLOTS];
    ScratchWrite *writes;
    size_t size;
} RwDisk;
static RwDisk disks[RW_TOTAL], *journal;
static u32 find_index[SLOTS];
static u8 writer[SLOTS];
u64 rw_disk_generation;

static int duplicate_file(HANDLE f, HANDLE *dest)
{
    HANDLE self = GetCurrentProcess();
    return DuplicateHandle(self, f, self, dest, 0, FALSE, DUPLICATE_SAME_ACCESS);
}

static int scratch(const char *full)
{
    char part = full[sizeof k_prefix - 1u];
    return part >= '3' && part <= '5' && full[sizeof k_prefix] == '\\';
}

/* Check the final handle path, not just the guest's drive letter. A
 * reparse point or hard link must not turn a save into an undo target. */
static int scratch_file(HANDLE file, const char *full)
{
    char path[512], base[512], root[512];
    BY_HANDLE_FILE_INFORMATION info;
    if (!scratch(full) || !GetFileInformationByHandle(file, &info) || info.nNumberOfLinks != 1) return 0;
    DWORD n = GetFinalPathNameByHandleA(file, path, sizeof path, FILE_NAME_NORMALIZED);
    DWORD m = GetFullPathNameA(s_root, sizeof root, root, NULL);
    if (!n || n >= sizeof path || !m || m >= sizeof root) return 0;
    int len = snprintf(base, sizeof base, "\\\\?\\%s\\partition%c\\", root, full[sizeof k_prefix - 1u]);
    return len > 0 && (size_t)len < sizeof base && !_strnicmp(path, base, (size_t)len);
}

static int protect_write(XbpObj *o, HANDLE f, LARGE_INTEGER off, DWORD len)
{
    LARGE_INTEGER old;
    DWORD got;
    if (!rw_enabled) return 1;
    if (g_scrub_replaying) { /* a preview never touches a file, and the recorded run did not write here */
        rewind_preview_fail("the replay wrote to the hard disk");
        return 0;
    }
    ++rw_disk_generation;
    if (!scratch_file(f, o->name)) {
        writer[o->a] = 1;
        rw_barrier();
        return !xbp_state_loading;
    }
    if (!journal) return !xbp_state_loading;
    if (off.QuadPart < 0 || !GetFileSizeEx(f, &old)) { rw_barrier(); return !xbp_state_loading; }
    u64 tail = old.QuadPart > off.QuadPart ? (u64)(old.QuadPart - off.QuadPart) : 0;
    DWORD bytes = tail < len ? (DWORD)tail : len;
    size_t size = sizeof(ScratchWrite) + bytes;
    if (xbp_state_loading) {
        if (journal != &disks[RW_ROLLBACK] || size > (128u << 20) - journal->size) return 0;
    } else if (journal->size + size > (16u << 20) || !rw_make_room(size)) {
        rw_barrier();
        return 1;
    }
    ScratchWrite *w = (ScratchWrite *)malloc(size);
    if (!w || (bytes && (!SetFilePointerEx(f, off, NULL, FILE_BEGIN) ||
                        !ReadFile(f, w->data, bytes, &got, NULL) || got != bytes)) ||
        !duplicate_file(f, &w->file)) {
        free(w);
        rw_barrier();
        return !xbp_state_loading;
    }
    w->offset = off;
    w->length = old;
    w->bytes = bytes;
    w->next = journal->writes;
    journal->writes = w;
    journal->size += size;
    rw_journal_bytes += size;
    return 1;
}

/* During reconstruction only validated cache files may be written.
 * The rollback checkpoint owns their undo list until verification. */
void rw_hdd_branch(void) { journal = &disks[RW_ROLLBACK]; }

static int drain(RwDisk *d, int undo)
{
    while (d->writes) {
        ScratchWrite *w = d->writes;
        DWORD got;
        if (undo && (!SetFilePointerEx(w->file, w->offset, NULL, FILE_BEGIN) ||
                     (w->bytes && (!WriteFile(w->file, w->data, w->bytes, &got, NULL) || got != w->bytes)) ||
                     !SetFilePointerEx(w->file, w->length, NULL, FILE_BEGIN) || !SetEndOfFile(w->file))) return 0;
        d->writes = w->next;
        CloseHandle(w->file);
        free(w);
    }
    rw_journal_bytes -= d->size;
    d->size = 0;
    return 1;
}

int rw_hdd_quiet(unsigned slot) { return !disks[slot].writes; }
int rw_hdd_undo(unsigned slot) { return drain(&disks[slot], 1); }

void rw_hdd_drop(unsigned slot)
{
    RwDisk *d = &disks[slot];
    if (d == journal) journal = NULL;
    drain(d, 0);
    for (u32 i = 1; i < SLOTS; ++i) {
        if (d->file[i]) CloseHandle(d->file[i]);
        d->file[i] = NULL;
    }
}

int rw_hdd_busy(void)
{
    for (u32 i = 1; i < SLOTS; ++i)
        if (writer[i] || s_delete[i]) return 1;
    return 0;
}

int rw_hdd_capture(unsigned slot)
{
    RwDisk *d = &disks[slot];
    for (u32 i = 1; i < SLOTS; ++i)
        if (s_file[i] && !duplicate_file(s_file[i], &d->file[i])) return 0;
    memcpy(d->mask, s_mask, sizeof s_mask);
    memcpy(d->index, find_index, sizeof find_index);
    if (slot < RW_SLOTS) journal = d;
    return 1;
}

int rw_hdd_restore(unsigned slot)
{
    RwDisk *d = &disks[slot];
    for (u32 i = 1; i < SLOTS; ++i) {
        if (s_file[i]) CloseHandle(s_file[i]);
        if (s_find[i] && s_find[i] != INVALID_HANDLE_VALUE) FindClose(s_find[i]);
        s_find[i] = s_file[i] = NULL;
        if (d->file[i] && !duplicate_file(d->file[i], &s_file[i])) return 0;
    }
    memset(writer, 0, sizeof writer);
    memset(s_delete, 0, sizeof s_delete);
    memcpy(s_mask, d->mask, sizeof s_mask);
    memcpy(find_index, d->index, sizeof find_index);
    for (u32 i = 0; i < XBP_K_OBJ_N; ++i) {
        XbpObj *o = xbp_obj(0x1000u + 4u * i);
        if (!o || o->type != XBP_OBJ_HFILE || !o->d || !find_index[o->a]) continue;
        u32 k = o->a;
        if (find_index[k] == ~0u) s_find[k] = INVALID_HANDLE_VALUE;
        else {
            char path[MAX_PATH + 64], base[MAX_PATH + 64];
            WIN32_FIND_DATAA fd;
            host(o->name, base, sizeof base);
            sprintf_s(path, sizeof path, "%s\\%s", base, s_mask[k][0] ? s_mask[k] : "*");
            s_find[k] = FindFirstFileA(path, &fd);
            if (s_find[k] == INVALID_HANDLE_VALUE) return 0;
            for (u32 j = 1; j < find_index[k]; ++j)
                if (!FindNextFileA(s_find[k], &fd)) return 0;
        }
    }
    if (slot < RW_SLOTS && !g_scrub_replaying) journal = d;
    return 1;
}
