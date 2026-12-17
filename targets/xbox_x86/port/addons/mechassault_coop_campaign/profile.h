#ifndef MA_PROFILE_H
#define MA_PROFILE_H
#include <windows.h>
#include <stdio.h>
#include "mp_kit.h"
#include "xbp_net.h"

/* 89150 signs 186C bytes at 386260 and writes the 18-byte header first.
 * The port runs the same guest writer on every lockstep peer. Export only
 * that profile, never the room's cache, player hierarchy or input handles. */
enum { MA_PROFILE = 0x386260, MA_PROFILE_SIZE = 0x1884, MA_HEADER = 0x18 };
static const wchar_t ma_slot[] = L"Co-Op Campaign";
static struct {
    u8 image[MA_PROFILE_SIZE];
    u32 tick, receipt;
    int pending, solo;
} ma_checkpoint;

static int ma_directory(const char *path)
{
    DWORD attr;
    if (CreateDirectoryA(path, NULL)) return 1;
    attr = GetFileAttributesA(path);
    return (attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY;
}

static int ma_atomic(const char *folder, const char *name, const void *data, DWORD length)
{
    char path[MAX_PATH], temp[MAX_PATH];
    DWORD done = 0;
    if (snprintf(path, sizeof path, "%s\\%s", folder, name) >= MAX_PATH ||
        snprintf(temp, sizeof temp, "%s.%lu.tmp", path, GetCurrentProcessId()) >= MAX_PATH) return 0;
    HANDLE f = CreateFileA(temp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    int ok = WriteFile(f, data, length, &done, NULL) && done == length && FlushFileBuffers(f);
    CloseHandle(f);
    if (ok && MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return 1;
    DeleteFileA(temp);
    return 0;
}

static int ma_persist(const u8 *bytes, u32 size, int shared, void *user)
{
    (void)user;
    const char *saves = host_arg("--save-dir");
    char folder[MAX_PATH];
    /* Xapi's name hash at 1F46A4, base 65536 modulo FFFFFFFFFFC5. */
    static const char *parts[] = {"hdd", "partition1", "UDATA", "4d530017", "03CE9A11D806"};
    static const wchar_t meta[] = L"\xfeffName=Co-Op Campaign\r\n";
    if (!shared || size != MA_PROFILE_SIZE || !saves || !*saves || strlen(saves) + 80 >= MAX_PATH) return 0;
    strcpy_s(folder, sizeof folder, saves);
    if (!ma_directory(folder)) return 0;
    for (unsigned i = 0; i < sizeof parts / sizeof *parts; ++i) {
        strcat_s(folder, sizeof folder, "\\");
        strcat_s(folder, sizeof folder, parts[i]);
        if (!ma_directory(folder)) return 0;
    }
    if (!ma_atomic(folder, "SaveMeta.xbx", meta, sizeof meta - sizeof *meta) ||
        !ma_atomic(folder, "MASave.sav", bytes, size)) return 0;
    port_log("Campaign co-op: shared profile committed %s (%u bytes)\n", folder, size);
    return 1;
}

static void ma_flush(void)
{
    if (!ma_checkpoint.pending || !xbp_net_active()) return;
    int result = mp_save_commit_confirmed(ma_checkpoint.tick, ma_checkpoint.receipt,
        ma_checkpoint.image, MA_PROFILE_SIZE, 1);
    if (result != MP_SAVE_LATER) ma_checkpoint.pending = 0;
}

static void ma_saved(XbCpu *c, u32 fn, XbpOrigFn orig, void *ctx)
{
    (void)fn; (void)ctx;
    u32 sp = c->esp, caller = rd32(sp);
    int active = !rd32(sp + 12) && (caller == 0x8a057 || (caller >= 0x8b1fb && caller <= 0x8b5eb));
    orig(c);
    if (!active || !(c->eax & 255u) || !xbp_net_active() || !np_current() ||
        xbp_net_catching_up() || np_silent()) return;
    /* 89205 and 89239 place the signed header at entry ESP - 11C.
     * Copy immediately, before another guest call can reuse this stack. */
    if (rd32(sp - 0x11c) != MA_PROFILE_SIZE) return;
    memcpy(ma_checkpoint.image, xbp_ram(sp - 0x11c, MA_HEADER), MA_HEADER);
    memcpy(ma_checkpoint.image + MA_HEADER, xbp_ram(MA_PROFILE, MA_PROFILE_SIZE - MA_HEADER),
           MA_PROFILE_SIZE - MA_HEADER);
    ma_checkpoint.tick = np_confirmed_tick(np_current());
    ++ma_checkpoint.receipt;
    ma_checkpoint.pending = 1;
    ma_flush();
}

/* MASave contains a signed campaign profile, with neither player objects
 * nor a party count. Keep its original difficulty and discard only the
 * transient extra-player state when retail has accepted the solo load. */
static int ma_sanitize(u8 *profile, u32 *length, void *user)
{
    (void)user;
    if (*length != MA_PROFILE_SIZE - MA_HEADER || profile != xbp_ram(MA_PROFILE, *length)) return 0;
    ma_checkpoint.solo = 1;
    wr32(0x3849e4, rd32(0x3849e4) & 1u);
    return 1;
}

static void ma_loaded(XbCpu *c, u32 fn, XbpOrigFn orig, void *ctx)
{
    (void)fn; (void)ctx;
    u32 name = rd32(c->esp + 8);
    const void *label = name ? xbp_ram(name, sizeof ma_slot) : NULL;
    int shared = label && !memcmp(label, ma_slot, sizeof ma_slot);
    orig(c);
    /* On disk +134 is the native profile difficulty. Runtime overrides
     * belong only to the match lookup and never enter this signed image. */
    if (!(c->eax & 255u) || xbp_net_active()) return;
    ma_checkpoint.solo = 0;
    u32 length = MA_PROFILE_SIZE - MA_HEADER;
    if (shared && mp_save_on_load(xbp_ram(MA_PROFILE, length), &length) == 1)
        port_log("Campaign co-op: solo profile verified by retail, difficulty=%u\n", rd32(0x386394));
}

static void ma_save_start(void)
{
    const MpSavePolicy policy = {"MechAssault", NULL, ma_persist, ma_sanitize};
    memset(&ma_checkpoint, 0, sizeof ma_checkpoint);
    mp_save_register(&policy, NULL);
}
#endif
