/* Included from xbp_kernel_hdd.c. A state's replay writes nothing to the hard disk, so a cache file the recorded run made
 * (partitions 3 to 5) could be missing, or another run's, when the game is given back: another data folder, a cleared
 * cache, a scene bundle on another computer. The replay makes every write again from guest memory, so each cache file the
 * recorded run made is made again from them, in <hdd>\replay. A state that verifies gets them under their own names, over
 * any file there; a refused one leaves the disk as it was. Nothing else is touched: not the player's saves, nor a cache file
 * that is older than the recording. */
#include "xbp_rewind_hdd.h"

/* What the recorded run left of one name, oldest first. */
typedef struct Made {
    struct Made *next;
    u32 number; /* its file in the replay folder */
    enum { MADE_GONE, MADE_FOLDER, MADE_FILE, MADE_KINDS } kind; /* in the order they are put back */
    char path[MAX_PATH + 64]; /* the host file it will be; "": a later one took the name */
} Made;
static Made *s_made, **s_made_end = &s_made;
static Made *s_own[SLOTS];           /* the open slot's file, when it is one of these */
static int s_lost;                   /* the replay folder could not be written */
static char s_last[SLOTS][MAX_PATH]; /* the last name a replayed directory listing gave; "": it had ended */

static HANDLE open_file(const char *path, DWORD how)
{
    return CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, how,
                       FILE_ATTRIBUTE_NORMAL, NULL);
}

static int rebuilds(const char *full) { return xbp_state_loading && !g_scrub_replaying && scratch(full); }

static Made *made_find(const char *path)
{
    for (Made *m = s_made; m; m = m->next)
        if (m->kind == MADE_FILE && !_stricmp(m->path, path)) return m;
    return NULL;
}

static Made *made_add(const char *path, int kind)
{
    static u32 number;
    Made *m = (Made *)calloc(1, sizeof *m);
    if (!m) { s_lost = 1; return NULL; }
    strcpy_s(m->path, sizeof m->path, path);
    m->kind = kind, m->number = ++number;
    *s_made_end = m, s_made_end = &m->next;
    return m;
}

static void replay_file(const Made *m, const char *type, char *out, size_t n)
{
    sprintf_s(out, n, "%s\\replay\\%lu-%u.%s", s_root, GetCurrentProcessId(), m->number, type);
}

/* The replay folder, without what a run that was killed in a load left there. */
static void replay_folder_open(void)
{
    char path[MAX_PATH + 64];
    WIN32_FIND_DATAA fd;
    sprintf_s(path, sizeof path, "%s\\replay", s_root);
    if (CreateDirectoryA(path, NULL)) return;
    strcat_s(path, sizeof path, "\\*-*");
    HANDLE f = FindFirstFileA(path, &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        HANDLE owner = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, strtoul(fd.cFileName, NULL, 10));
        if (owner) { CloseHandle(owner); continue; }
        sprintf_s(path, sizeof path, "%s\\replay\\%s", s_root, fd.cFileName);
        DeleteFileA(path);
    } while (FindNextFileA(f, &fd));
    FindClose(f);
}

static void replay_folder(const char *full, const char *path)
{
    if (rebuilds(full)) made_add(path, MADE_FOLDER);
}

/* An open that succeeded in the recorded run. at: the file's attributes then; how: what the run asked for. */
static HANDLE replay_open(const char *full, const char *path, DWORD at, DWORD how, u32 slot)
{
    char name[MAX_PATH + 64];
    int fresh = at == INVALID_FILE_ATTRIBUTES || how == CREATE_ALWAYS || how == TRUNCATE_EXISTING;
    Made *m = rebuilds(full) ? made_find(path) : NULL;
    s_own[slot] = NULL;
    if (!m && (!fresh || !rebuilds(full))) return open_file(path, OPEN_EXISTING);
    if (!s_made) replay_folder_open();
    if (!m && (m = made_add(path, MADE_FILE)) == NULL) return INVALID_HANDLE_VALUE;
    replay_file(m, "tmp", name, sizeof name);
    HANDLE f = open_file(name, fresh ? CREATE_ALWAYS : OPEN_EXISTING);
    if (f == INVALID_HANDLE_VALUE) s_lost = 1;
    else s_own[slot] = m;
    return f;
}

static void replay_write(u32 slot, u64 off, const void *data, DWORD bytes)
{
    LARGE_INTEGER at = {.QuadPart = (LONGLONG)off};
    DWORD got = 0;
    if (!xbp_state_loading || !s_own[slot] || !bytes) return;
    if (!SetFilePointerEx(s_file[slot], at, NULL, FILE_BEGIN) || !WriteFile(s_file[slot], data, bytes, &got, NULL) || got != bytes)
        s_lost = 1;
}

static void replay_rename(u32 slot, const char *from, const char *to)
{
    Made *m = s_own[slot], *old = made_find(to);
    if (!m || m == old) return;
    if (old) old->path[0] = 0;
    strcpy_s(m->path, sizeof m->path, to);
    made_add(from, MADE_GONE);
}

static int replay_delete(u32 slot)
{
    if (s_own[slot]) s_own[slot]->kind = MADE_GONE;
    return xbp_state_loading;
}

/* A file someone still has open cannot be replaced, but it can be moved out of the way. */
static int put_file(const Made *m, const char *name)
{
    char old[MAX_PATH + 64], folder[MAX_PATH + 64];
    strcpy_s(folder, sizeof folder, m->path);
    for (char *q = folder + strlen(s_root); (q = strchr(q + 1, '\\')) != NULL; *q = '\\') *q = 0, CreateDirectoryA(folder, NULL);
    if (MoveFileExA(name, m->path, MOVEFILE_REPLACE_EXISTING)) return 1;
    replay_file(m, "old", old, sizeof old);
    if (!MoveFileExA(m->path, old, MOVEFILE_REPLACE_EXISTING)) return 0;
    int ok = MoveFileExA(name, m->path, 0) || (MoveFileExA(old, m->path, 0), 0);
    DeleteFileA(old);
    return ok;
}

/* A listing goes on after the last name it gave; without that name now, it is at its end. */
static void settle_listing(const XbpObj *o, u32 s)
{
    char path[MAX_PATH + 64], base[MAX_PATH + 64];
    WIN32_FIND_DATAA fd;
    if (!s_last[s][0]) return;
    host(o->name, base, sizeof base);
    sprintf_s(path, sizeof path, "%s\\%s", base, s_mask[s][0] ? s_mask[s] : "*");
    HANDLE f = FindFirstFileA(path, &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    for (u32 n = 1;; ++n) {
        if (!_stricmp(fd.cFileName, s_last[s])) { s_find[s] = f, find_index[s] = n; return; }
        if (!FindNextFileA(f, &fd)) break;
    }
    FindClose(f);
}

static int hard_disk_handle(const XbpObj *o) { return o && o->type == XBP_OBJ_HFILE && o->a && o->a < SLOTS; }

/* The load's end. keep: the state verified, and the disk becomes the one it was saved with. */
void rw_hdd_rebuilt(int keep)
{
    char name[MAX_PATH + 64];
    for (int kind = 0; keep && kind < MADE_KINDS; ++kind)
        for (const Made *m = s_made; m; m = m->next) {
            if (m->kind != kind || !m->path[0]) continue;
            replay_file(m, "tmp", name, sizeof name);
            if (kind == MADE_GONE) DeleteFileA(m->path);
            else if (kind == MADE_FOLDER) CreateDirectoryA(m->path, NULL);
            else if (!put_file(m, name)) port_log("hdd: %s could not be put back\n", m->path);
        }
    for (Made *m = s_made, *next; m; m = next) {
        next = m->next;
        replay_file(m, "tmp", name, sizeof name);
        DeleteFileA(name); /* what was not put back */
        free(m);
    }
    if (s_made) sprintf_s(name, sizeof name, "%s\\replay", s_root), RemoveDirectoryA(name);
    s_made = NULL, s_made_end = &s_made, s_lost = 0;
    memset(s_own, 0, sizeof s_own);
    for (u32 i = 0; keep && i < XBP_K_OBJ_N; ++i) {
        XbpObj *o = xbp_obj(0x1000u + 4u * i);
        if (hard_disk_handle(o) && o->d && s_find[o->a] == INVALID_HANDLE_VALUE) settle_listing(o, o->a);
    }
}

/* The replay's end: every handle the game holds gets its host file. NULL, or why one cannot, in the player's words. */
const char *rw_hdd_settle(void)
{
    static char why[400];
    if (s_lost) return "the game's hard disk folder could not be written (is the drive full?)";
    for (u32 i = 0; i < XBP_K_OBJ_N; ++i) {
        XbpObj *o = xbp_obj(0x1000u + 4u * i);
        if (!hard_disk_handle(o)) continue;
        u32 s = o->a;
        if (o->d && writer[s]) {
            if (s_find[s] && s_find[s] != INVALID_HANDLE_VALUE) FindClose(s_find[s]);
            s_find[s] = INVALID_HANDLE_VALUE, find_index[s] = ~0u, writer[s] = 0; /* rw_hdd_rebuilt takes it up again */
        } else if (s_mask[s][0] == '#') {
            char path[MAX_PATH + 64];
            host(o->name, path, sizeof path); /* renamed since it was opened, perhaps */
            HANDLE f = o->b ? INVALID_HANDLE_VALUE : open_file(path, OPEN_EXISTING);
            if (f == INVALID_HANDLE_VALUE) {
                sprintf_s(why, sizeof why, "%s was open and is not in this game's hard disk folder", path + strlen(s_root) + 1);
                return why;
            }
            s_file[s] = f, s_mask[s][0] = 0, writer[s] = 0;
        }
    }
    return rw_hdd_busy() ? "a file on the hard disk was still being written" : NULL;
}
