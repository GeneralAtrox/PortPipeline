/* Shared room identity and the mode agreed before either peer runs guest code. */
#include "console.h"
static int digest(const void *p, u32 bytes, u8 out[32])
{
    return BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, (PUCHAR)p, bytes, out, 32));
}

static int room_doubled;
int xbp_net_doubled(void) { return room_doubled; }

#ifdef RW_FIBERS
static NpGame live_game;
static int room_manifest(int doubled)
{
    char manifest[4096] = {0};
    size_t used = 0;
    for (unsigned i = 0; i < PORT_ADDONS_MAX; ++i) {
        const PortAddon *a = port_addon_info(i);
        if (!a) break;
        /* A room must agree on gameplay hooks before its first guest tick.
         * Display choices and local pad routing remain peer-local. */
        int enabled = (a->flags & PORT_ADDON_NETPLAY) && port_addon_enabled(a->name);
        int n = _snprintf_s(manifest + used, 4096u - used, _TRUNCATE, "%s%s\n",
                            a->name, enabled ? "=on" : "");
        if (n < 0) return 0;
        used += (size_t)n;
    }
    /* Tier 0 folds these fields into the code identity for every admission path. */
    settings.sim_hz = xbp_room_hz(doubled);
    if (port_console.native_c_digest)
        memcpy(settings.native_c_digest, port_console.native_c_digest, sizeof settings.native_c_digest);
    if (!digest(manifest, (u32)used, settings.mod_digest)) return 0;
    room_doubled = doubled;
    return 1;
}

static int identity(void)
{
    if (!room_manifest(xbp_rate_for_room()) ||
        !digest(xbp_disc_digest, 64, settings.digest)) return 0;
    wchar_t path[MAX_PATH];
    DWORD len = GetModuleFileNameW(NULL, path, MAX_PATH);
    if (!len || len >= MAX_PATH) return 0;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    DWORD bytes = GetFileSize(file, NULL);
    HANDLE mapping = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
    const void *image = mapping ? MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0) : NULL;
    int ok = image && bytes != INVALID_FILE_SIZE && digest(image, bytes, settings.code_digest);
    if (image) UnmapViewOfFile(image);
    if (mapping) CloseHandle(mapping);
    CloseHandle(file);
    return ok;
}
#endif
