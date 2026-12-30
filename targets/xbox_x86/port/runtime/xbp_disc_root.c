/* Where an extracted Xbox game lives below the folder the launcher names. Phangrade passes its install folder with
 * --root. The game's files are in it, or where a port's extractor puts them: artifacts\<region>\files. The region's
 * name is not fixed: every folder of artifacts is looked in, and of several the one this build was made from wins.
 * Only folders and names from the host listing are used, and filesystem links are passed over, as the index does.
 *
 * Nearest existing: install.c find_image (a disc image below the assets folder; it knows sheets and ISOs, not this layout). */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "xbp.h"
#include "region_guard.h"

#define PATH_CAP 1024u
extern const char xbp_expected_sha256[];

static int usable(const char *path, int dir)
{
    DWORD a = port_file_attributes(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_REPARSE_POINT) && !(a & FILE_ATTRIBUTE_DIRECTORY) == !dir;
}

static int join(char *out, const char *dir, const char *leaf)
{
    size_t n = strlen(dir);
    const char *sep = n && (dir[n - 1] == '\\' || dir[n - 1] == '/') ? "" : "\\";
    int len = snprintf(out, PATH_CAP, "%s%s%s", dir, sep, leaf);
    return len > 0 && (u32)len < PATH_CAP;
}

static int has_xbe(const char *dir)
{
    char path[PATH_CAP];
    return join(path, dir, "default.xbe") && usable(path, 0);
}

static int is_this_build(const char *dir)
{
    char path[PATH_CAP], hex[65];
    FILE *f = join(path, dir, "default.xbe") ? port_fopen(path, "rb") : NULL;
    long size = 0;
    u8 *file = NULL;
    int same = 0;
    if (!f) return 0;
    if (!fseek(f, 0, SEEK_END) && (size = ftell(f)) > 0 && !fseek(f, 0, SEEK_SET)) file = malloc((size_t)size);
    if (file && fread(file, 1, (size_t)size, f) == (size_t)size && port_sha256_hex(file, (size_t)size, hex))
        same = !strcmp(hex, xbp_expected_sha256);
    free(file);
    fclose(f);
    return same;
}

/* dir's game folder into out: 0 found, else the start error (4 a path too long, 5 no default.xbe) */
int xbp_disc_root(const char *dir, char *out, u32 cap)
{
    char base[PATH_CAP], path[PATH_CAP], leaf[PATH_CAP], best[PATH_CAP] = "", looked[240] = "";
    WIN32_FIND_DATAA f = {0};
    size_t n = strlen(dir);
    int matched = 0;
    if (n + 1u > PATH_CAP || n + 1u > cap) return port_media_fail(4, "The path of the Xbox game folder is too long.");
    memcpy(base, dir, n + 1u);
    while (n > 1u && (base[n - 1] == '\\' || base[n - 1] == '/') && base[n - 2] != ':') base[--n] = 0;
    if (has_xbe(base)) return strcpy_s(out, cap, base), 0;

    HANDLE h = INVALID_HANDLE_VALUE;
    if (join(path, base, "artifacts") && usable(path, 1) && join(path, base, "artifacts\\*")) h = port_find_first_file(path, &f);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                !strcmp(f.cFileName, ".") || !strcmp(f.cFileName, ".."))
                continue;
            int len = snprintf(leaf, sizeof leaf, "artifacts\\%s\\files", f.cFileName);
            if (len < 0 || (size_t)len >= sizeof leaf || !join(path, base, leaf) || !usable(path, 1)) continue;
            size_t used = strlen(looked);
            if (used + (size_t)len + 2u < sizeof looked) snprintf(looked + used, sizeof looked - used, ", %s", leaf);
            if (!has_xbe(path)) continue;
            int this_build = is_this_build(path);
            if (*best && (matched || (!this_build && _stricmp(path, best) > 0))) continue; /* none matches: the first by name */
            strcpy_s(best, sizeof best, path), matched = this_build;
        } while (port_find_next_file(h, &f));
        FindClose(h);
    }
    if (!*best)
        return port_media_fail(5, "There is no default.xbe in %s. Looked in that folder and in its %s.", base,
                               *looked ? looked + 2 : "artifacts\\<region>\\files");
    if (strcpy_s(out, cap, best)) return port_media_fail(4, "The path of the Xbox game folder is too long.");
    port_log("media: the game's files are in %s\n", out);
    return 0;
}
