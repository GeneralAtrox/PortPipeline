/* Immutable, path-for-path replacements for the original Xbox disc.
 * Keep the guest's files and cache separate from the player's stock saves. */
#define HITZ_MODS 0x484d4f44u
#define HITZ_LIMIT (256u * 1024u * 1024u)
static struct {
    void *data[256];
    char identities[256][130];
    unsigned count;
    u32 bytes;
} hitz_files;

static void hitz_unmount(void)
{
    xbp_hook_remove(HITZ_MODS);
    while (hitz_files.count) free(hitz_files.data[--hitz_files.count]);
    hitz_files.bytes = 0;
}

static int hitz_replace(const char *file, const char *relative, const WIN32_FIND_DATAA *info)
{
    XbpDiscEnt entry;
    if (!xbp_disc_find(relative, &entry) || entry.dir) {
        port_log("hitz_mods: no retail file for %s\n", relative);
        return 1;
    }
    DWORD size = info->nFileSizeLow;
    if (hitz_files.count >= _countof(hitz_files.data) || info->nFileSizeHigh ||
        !size || size > HITZ_LIMIT - hitz_files.bytes) return 0;
    FILE *f = NULL;
    if (fopen_s(&f, file, "rb")) return 0;
    void *data = malloc(size);
    char digest[65];
    char *id = hitz_files.identities[hitz_files.count];
    int ok = data && fread(data, 1, size, f) == size && fgetc(f) == EOF && !ferror(f)
             && xbp_sha256(data, size, digest) && xbp_sha256(relative, strlen(relative), id)
             && xbp_disc_local_add(HITZ_MODS, relative, data, size);
    fclose(f);
    if (!ok) {
        free(data);
        return 0;
    }
    memcpy(id + 65, digest, sizeof digest);
    hitz_files.data[hitz_files.count++] = data;
    hitz_files.bytes += size;
    port_log("hitz_mods: mounted %s %lu bytes %s\n", relative, size, digest);
    return 1;
}

static int hitz_walk(const char *root, size_t prefix, int depth)
{
    WIN32_FIND_DATAA info;
    char path[MAX_PATH];
    int n = snprintf(path, sizeof path, "%s\\*", root);
    if (n < 0 || n >= MAX_PATH || depth > 12) return 0;
    HANDLE search = FindFirstFileA(path, &info);
    if (search == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    int ok = 1;
    do {
        const char *name = info.cFileName;
        if (*name == '.' || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        n = snprintf(path, sizeof path, "%s\\%s", root, name);
        if (n < 0 || n >= MAX_PATH) ok = 0;
        else if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ok = hitz_walk(path, prefix, depth + 1);
        else ok = hitz_replace(path, path + prefix, &info);
        if (!ok) break;
    } while (FindNextFileA(search, &info));
    ok = ok && GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(search);
    return ok;
}

static int hitz_mount(void)
{
    char path[MAX_PATH];
    int n = snprintf(path, sizeof path, "%s\\mods\\hitz", host_data_folder());
    if (strcmp(xbp_disc_digest, MODULE_XBE) || n < 0 || n >= MAX_PATH) return 0;
    char profile[65];
    DWORD attributes = GetFileAttributesA(path);
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !(attributes & FILE_ATTRIBUTE_REPARSE_POINT) && hitz_walk(path, (size_t)n + 1, 0) &&
        hitz_files.count && xbp_sha256(hitz_files.identities, hitz_files.count * sizeof hitz_files.identities[0], profile) &&
        xbp_hdd_isolate(profile)) return 1;
    hitz_unmount();
    port_log("hitz_mods: no usable overlay in %s, using retail files\n", path);
    return 0;
}

static const PortAddon hitz_mods = {
    "hitz_mods", "Editable disc overlays", "Load local Xbox files from mods/hitz with separate saves", "Game",
    0, PORT_ADDON_SAVE_ISOLATED, NULL, hitz_mount, hitz_unmount, NULL
};
