#ifndef MA_SEED_H
#define MA_SEED_H
#include "host.h"

/* Live play starts on an empty private disk. The only data taken from
 * the host is the signed Co-Op Campaign save. On replay every seat
 * populates the same directory before entering retail profile selection. */
enum { MA_SEED_BYTES = 0x1884 };
static u8 ma_seed[MA_SEED_BYTES];
static int ma_has_seed;

static int ma_read_seed(void)
{
    const char *saves = host_arg("--save-dir");
    char path[MAX_PATH];
    if (!saves || !*saves || snprintf(path, sizeof path,
        "%s\\hdd\\partition1\\UDATA\\4d530017\\03CE9A11D806\\MASave.sav", saves) >= MAX_PATH) return 0;
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD got;
    int ok = GetFileSize(f, NULL) == sizeof ma_seed &&
             ReadFile(f, ma_seed, sizeof ma_seed, &got, NULL) && got == sizeof ma_seed;
    CloseHandle(f);
    return ok;
}

static int ma_seed_file(XbCpu *c, const char *suffix, const void *data, u32 n)
{
    char path[128];
    sprintf_s(path, sizeof path, "\\Device\\Harddisk0\\partition1\\UDATA%s", suffix);
    u32 slot = c->esp + 40, io = c->esp + 48, buf = c->esp + 64;
    if (xbp_hdd_open(path, GENERIC_WRITE, slot, io, data ? 5 : 3, data ? 0x40 : 1)) return 0;
    u32 h = rd32(slot);
    XbpObj *o = xbp_obj(h);
    int ok = 1;
    if (data) {
        memcpy(xbp_ram(buf, n), data, n);
        memset(xbp_ram(c->esp, 40), 0, 40);
        wr32(c->esp + 4, h);
        wr32(c->esp + 20, io);
        wr32(c->esp + 24, buf);
        wr32(c->esp + 28, n);
        ok = !xbp_hdd_rw(c, o, 1) && rd32(io + 4) == n;
    }
    xbp_hdd_close(o);
    xbp_obj_close(h);
    return ok;
}

static void ma_restore_seed(XbCpu *c)
{
    if (!ma_has_seed) return;
    static const wchar_t meta[] = L"\xfeffName=Co-Op Campaign\r\n";
    XbCpu scratch = *c;
    scratch.esp -= MA_SEED_BYTES + 80;
    int ok = xbp_ram(scratch.esp, MA_SEED_BYTES + 80) &&
             ma_seed_file(&scratch, "", NULL, 0) &&
             ma_seed_file(&scratch, "\\4d530017", NULL, 0) &&
             ma_seed_file(&scratch, "\\4d530017\\03CE9A11D806", NULL, 0) &&
             ma_seed_file(&scratch, "\\4d530017\\03CE9A11D806\\SaveMeta.xbx", meta, sizeof meta - 2) &&
             ma_seed_file(&scratch, "\\4d530017\\03CE9A11D806\\MASave.sav", ma_seed, sizeof ma_seed);
    ma_has_seed = 0;
    port_log("Campaign co-op: host profile import %s\n", ok ? "complete" : "failed");
}
#endif
