/* Where the Xbox hard disk lives: <--save-dir>\hdd when the launcher names a save folder (userdata\saves\hdd), else
 * the "hdd" folder beside the run's log, as before (a check run or a replay names none). A disk an older build kept
 * beside the log moves to the save folder the first time, whole: a rename, nothing copied or deleted. If it cannot
 * move, the run keeps using it where it is. Included once, by xbp_kernel_hdd.c. */
#ifndef XBP_HDD_ROOT_H
#define XBP_HDD_ROOT_H

static void hdd_make_dirs(const char *path)
{
    char p[MAX_PATH];
    strcpy_s(p, sizeof p, path);
    for (char *q = p + (strlen(p) > 3 ? 3 : 0); *q; q++) {
        if (*q != '\\' && *q != '/') continue;
        char c = *q;
        *q = 0;
        CreateDirectoryA(p, NULL);
        *q = c;
    }
    CreateDirectoryA(p, NULL);
}

static void hdd_root(char *root, size_t cap)
{
    const char *log = port_log_path(), *cut = strrchr(log, '\\'), *cut2 = strrchr(log, '/');
    size_t n = cut2 > cut ? (size_t)(cut2 - log) : cut ? (size_t)(cut - log) : 0;
    const char *saves = host_arg("--save-dir");
    char beside[MAX_PATH];
    sprintf_s(beside, sizeof beside, "%.*s%shdd", (int)n, log, n ? "\\" : "");
    if (!saves || !*saves || strlen(saves) + 80 >= MAX_PATH) {
        strcpy_s(root, cap, beside);
        if (!xbp_state_loading) CreateDirectoryA(root, NULL);
        return;
    }
    sprintf_s(root, cap, "%s\\hdd", saves);
    DWORD now = GetFileAttributesA(root), old = GetFileAttributesA(beside);
    if (now == INVALID_FILE_ATTRIBUTES && old != INVALID_FILE_ATTRIBUTES && (old & FILE_ATTRIBUTE_DIRECTORY) &&
        _stricmp(root, beside)) {
        hdd_make_dirs(saves);
        if (MoveFileExA(beside, root, MOVEFILE_WRITE_THROUGH)) {
            port_log("hdd: moved %s to %s\n", beside, root);
        } else {
            port_log("hdd: kept %s (moving it to %s failed: %lu)\n", beside, root, GetLastError());
            strcpy_s(root, cap, beside);
            return;
        }
    }
    if (!xbp_state_loading) hdd_make_dirs(root);
}
#endif
