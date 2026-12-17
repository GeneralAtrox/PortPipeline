/* PAL v2 mounts U: here. XCreateSaveGame("BlitzCoop") supplies the
 * directory name. Never accept a path from the network. */
#define DRO_DIR "9CA2D91EA453"
#define DRO_TITLE "partition1\\UDATA\\55530004\\"
#define DRO_PROFILE 0x5634a0u
#define DRO_SLOT 0x563908u
#define DRO_UCR 0x563578u
#define DRO_CR 0x563900u
enum { DRO_CON_MAX = 16384, DRO_SAV_MAX = 8192, DRO_SIG = 20, DRO_BALANCE = 20 + 0xd8 };
static char dro_root[MAX_PATH], dro_personal[64];

static int dro_directory(const char *path)
{
    if (!CreateDirectoryA(path, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    DWORD a = GetFileAttributesA(path);
    return (a & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY;
}

static int dro_storage(void)
{
    const char *dir = host_arg("--save-dir");
    if (dir && *dir && !dro_directory(dir)) return 0;
    const char *log = port_log_path();
    const char *end = log + strlen(log);
    while (end > log && end[-1] != '\\' && end[-1] != '/') --end;
    int n = dir && *dir ? snprintf(dro_root, MAX_PATH, "%s\\hdd", dir) :
                          snprintf(dro_root, MAX_PATH, "%.*shdd", (int)(end - log), log);
    if (n < 0 || n + 110 >= MAX_PATH || !dro_directory(dro_root)) return 0;
    const char *parts[] = {"\\partition1", "\\UDATA", "\\55530004"};
    for (unsigned i = 0; i < _countof(parts); ++i) {
        strcat_s(dro_root, MAX_PATH, parts[i]);
        if (!dro_directory(dro_root)) return 0;
    }
    return 1;
}

static u32 dro_read(const char *name, u8 *data, u32 cap)
{
    char path[MAX_PATH];
    sprintf_s(path, sizeof path, "%s\\%s", dro_root, name);
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    DWORD size = GetFileSize(file, NULL), got;
    int ok = size && size <= cap && ReadFile(file, data, size, &got, NULL) && got == size;
    CloseHandle(file);
    return ok ? size : 0;
}

static int dro_write(const char *name, const u8 *data, u32 size)
{
    char path[MAX_PATH], temp[MAX_PATH];
    sprintf_s(path, sizeof path, "%s\\%s", dro_root, name);
    sprintf_s(temp, sizeof temp, "%s.%lu.new", path, GetCurrentProcessId());
    HANDLE file = CreateFileA(temp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    DWORD done;
    int ok = WriteFile(file, data, size, &done, NULL) && done == size && FlushFileBuffers(file);
    CloseHandle(file);
    if (ok && MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return 1;
    DeleteFileA(temp);
    return 0;
}

/* Read back the retail signed image, or install a setup file on the private
 * disk. File operations go through the kit, including during replay. */
static u32 dro_file(XbCpu *cpu, const char *name, u8 *data, u32 cap, int write)
{
    char path[128];
    sprintf_s(path, sizeof path, "\\Device\\Harddisk0\\" DRO_TITLE DRO_DIR "\\%s", name);
    XbCpu c = *cpu;
    c.esp -= cap + 64;
    u32 slot = c.esp + 40, io = c.esp + 48, buf = c.esp + 64;
    if (!xbp_ram(c.esp, cap + 64) ||
        xbp_hdd_open(path, write ? GENERIC_WRITE : GENERIC_READ, slot, io, write ? 5 : 1, 0x40)) return 0;
    u32 h = rd32(slot);
    XbpObj *o = xbp_obj(h);
    memset(xbp_ram(c.esp, 40), 0, 40);
    wr32(c.esp + 4, h);
    wr32(c.esp + 20, io);
    wr32(c.esp + 24, buf);
    wr32(c.esp + 28, cap);
    if (write) memcpy(xbp_ram(buf, cap), data, cap);
    u32 n = xbp_hdd_rw(&c, o, write) ? 0 : rd32(io + 4);
    if (!write && n) memcpy(data, xbp_ram(buf, n), n);
    xbp_hdd_close(o);
    xbp_obj_close(h);
    return n;
}

static u32 dro_word(const u8 *p)
{
    u32 value;
    memcpy(&value, p, 4);
    return value;
}

static void dro_remember_profile(void)
{
    const char *name = (const char *)xbp_ram(DRO_PROFILE, 20);
    const char *path = (const char *)xbp_ram(0x564338, 260);
    dro_personal[0] = 0;
    if (!memchr(path, 0, 260) || strncmp(path, "U:\\", 3) || strspn(path + 3, "0123456789abcdefABCDEF") != 12 ||
        path[15] != '\\' || !name[0] || !memchr(name, 0, 20) ||
        strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 ") != strlen(name)) return;
    sprintf_s(dro_personal, sizeof dro_personal, "%.12s\\%s.sav", path + 3, name);
}

/* Xbox Mode A seals setup before tick 1. Only campaign files travel.
 * The peer's profile, playlist and unlock balance are never in the blob. */
static int dro_seal(NpSession *room)
{
    u8 *blob = malloc(NP_MAX_SETUP);
    if (!blob) return 0;
    memcpy(blob, "DRC1", 4);
    u32 used = 4, got;
    if (!dro_storage()) { free(blob); return 0; }
    {
        for (u32 i = 1; i <= 50; ++i) {
            char file[48];
            sprintf_s(file, sizeof file, DRO_DIR "\\%u.con", i);
            u8 data[DRO_CON_MAX];
            u32 n = dro_read(file, data, sizeof data);
            if (!n) continue;
            if (n < 0x258 || dro_word(data + 32) != i || used + 8 + n > NP_MAX_SETUP) {
                free(blob);
                return 0;
            }
            memcpy(blob + used, &i, 4);
            memcpy(blob + used + 4, &n, 4);
            memcpy(blob + used + 8, data, n);
            used += 8 + n;
        }
    }
    np_set_setup(room, blob, used);
    free(blob);
    return np_setup(room, &got) && got == used;
}

static int dro_seed(const u8 *data, u32 n, void *user)
{
    XbCpu *cpu = user;
    if (!cpu || n < 4 || memcmp(data, "DRC1", 4)) return 0;
    u32 previous = 0;
    for (u32 pos = 4; pos < n; ) {
        if (n - pos < 8) return 0;
        u32 slot = dro_word(data + pos), size = dro_word(data + pos + 4);
        pos += 8;
        if (slot <= previous || slot > 50 || size < 0x258 || size > DRO_CON_MAX ||
            size > n - pos || dro_word(data + pos + 32) != slot) return 0;
        char file[32];
        sprintf_s(file, sizeof file, "%u.con", slot);
        if (dro_file(cpu, file, (u8 *)(data + pos), size, 1) != size) return 0;
        previous = slot;
        pos += size;
    }
    if (previous) {
        /* fb5f0 enumerates numbers below the next free campaign ID. */
        wr32(0x5635b0, previous + 1);
        XbCpu call = *cpu;
        u32 profile = DRO_PROFILE;
        xbp_guest_call(&call, 0xfb5f0, 1, &profile);
    }
    return 1;
}
