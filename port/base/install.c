/* The launcher contract (Lodoss's, so one launcher drives every port; port/README.md "Launcher contract"):
 *
 *   port.exe --setup-only [--no-dialog] --data-directory WORK --disc IMAGE
 *       checks the image is this game (game.json boot_sha256), copies it (the .cue or .gdi and its track files, or the
 *       single .iso or .ciso) into WORK\assets\disc, checks the copy, then writes WORK\installation.json
 *       {"version", "assets"} last.
 *   port.exe --assets DIR --verify-assets
 *       checks the image in DIR. Neither opens a window or the sound device.
 *   A kit whose setup builds its own files (console_install: the Xbox 360 kit's x360_setup.c) leaves an image.bin in
 *   DIR instead of a disc; port_find_image finds that too, and a play run is given it as --disc.
 *
 * Exit codes: 0 done, 1 another failure (a copy that failed), 4 the disc is missing or unreadable, 5 it is another
 * game or region. A failure prints one plain line to stderr and the log. base/host_main.cpp calls these. */
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "base.h"
#include "console.h"
#include "region_guard.h"
#include "host.h"

#define MAX_FILES 128
#define PATH_CAP 1024
#define ASSETS "assets\\disc"


typedef struct {
    char name[MAX_FILES][PATH_CAP]; /* as the image names them, relative to its folder */
    int n;
} FileList;

int port_install_fail(int code, const char *fmt, ...)
{
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf_s(line, sizeof line, _TRUNCATE, fmt, ap);
    va_end(ap);
    return port_media_fail(code, "%s", line);
}

static int is_file(const char *path)
{
    DWORD a = port_file_attributes(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static void folder_of(const char *path, char *out, size_t cap)
{
    strncpy_s(out, cap, path, _TRUNCATE);
    char *slash = strrchr(out, '\\'), *fwd = strrchr(out, '/');
    if (fwd > slash) slash = fwd;
    if (slash) slash[1] = 0;
    else out[0] = 0;
}

static const char *base_of(const char *path)
{
    const char *slash = strrchr(path, '\\'), *fwd = strrchr(path, '/');
    if (fwd > slash) slash = fwd;
    return slash ? slash + 1 : path;
}

/* A track file's name as the image gives it, kept as the name the file is there under: UTF-8, else the sheet's Shift-JIS
 * or ANSI bytes made UTF-8 (port_sheet_path). */
static void add_name(FileList *l, const char *dir, const char *raw, size_t len)
{
    char given[PATH_CAP], full[2 * PATH_CAP];
    if (l->n >= MAX_FILES || !len || len >= PATH_CAP) return;
    memcpy(given, raw, len);
    given[len] = 0;
    port_sheet_path(dir, given, full, sizeof full);
    const char *p = strchr(given, ':') || given[0] == '\\' || given[0] == '/' ? full : full + strlen(dir);
    if ((len = strlen(p)) == 0 || len >= PATH_CAP) return;
    for (int i = 0; i < l->n; i++)
        if (strlen(l->name[i]) == len && !_strnicmp(l->name[i], p, len)) return;
    memcpy(l->name[l->n], p, len);
    l->name[l->n++][len] = 0;
}

/* A disc that is one file, naming no tracks: Original Xbox (.iso, .xiso, .xiso.iso), GameCube (.iso, .ciso). */
static int single_file(const char *image)
{
    const char *dot = strrchr(base_of(image), '.');
    return dot && (!_stricmp(dot, ".iso") || !_stricmp(dot, ".xiso") || !_stricmp(dot, ".ciso"));
}

/* The track files a .cue (FILE "name" lines) or a .gdi (the fifth field of each track line) names; none for a
 * single-file disc. 0 when a sheet cannot be read or names no file. */
static int list_files(const char *image, FileList *l)
{
    FILE *f = NULL;
    char line[PATH_CAP + 64], dir[PATH_CAP];
    size_t n = strlen(image);
    int gdi = n > 4 && !_stricmp(image + n - 4, ".gdi"), first = 1;
    l->n = 0;
    if (single_file(image)) return 1;
    if ((f = port_sheet_open(image)) == NULL) return 0;
    folder_of(image, dir, sizeof dir);
    while (fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!gdi) {
            if (strncmp(p, "FILE \"", 6) || !strchr(p + 6, '"')) continue;
            add_name(l, dir, p + 6, (size_t)(strchr(p + 6, '"') - (p + 6)));
            continue;
        }
        if (first) { /* the track count */
            first = 0;
            continue;
        }
        for (int k = 0; k < 4 && *p; k++) {
            while (*p && *p != ' ' && *p != '\t') p++;
            while (*p == ' ' || *p == '\t') p++;
        }
        char *end = *p == '"' ? strchr(++p, '"') : p + strcspn(p, " \t\r\n");
        if (end) add_name(l, dir, p, (size_t)(end - p));
    }
    fclose(f);
    return l->n > 0;
}

/* 0 when the image is this game, else 4 (missing or unreadable) or 5 (another game or region): the files the image lists
 * are checked here, the game by the console (console_check_image). */
static int check_image(const char *image)
{
    FileList *l = (FileList *)calloc(1, sizeof *l);
    char dir[PATH_CAP], path[2 * PATH_CAP];
    if (!l) return port_install_fail(1, "out of memory");
    if (!is_file(image) || !list_files(image, l)) {
        free(l);
        return port_install_fail(4, "the disc image %s is missing or unreadable", image);
    }
    folder_of(image, dir, sizeof dir);
    for (int i = 0; i < l->n; i++) {
        _snprintf_s(path, sizeof path, _TRUNCATE, "%s%s", strchr(l->name[i], ':') ? "" : dir, l->name[i]);
        if (!is_file(path)) {
            int code = port_install_fail(4, "the disc image's track file %s is missing", path);
            free(l);
            return code;
        }
    }
    free(l);
    return console_check_image(image);
}

/* The first file in dir matching one of kinds, in their order. */
static int find_in(const char *dir, const char *const *kinds, int n, char *out, size_t cap)
{
    char pattern[PATH_CAP];
    WIN32_FIND_DATAA fd;
    for (int k = 0; k < n; k++) {
        _snprintf_s(pattern, sizeof pattern, _TRUNCATE, "%s\\%s", dir, kinds[k]);
        HANDLE h = port_find_first_file(pattern, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            FindClose(h);
            return _snprintf_s(out, cap, _TRUNCATE, "%s\\%s", dir, fd.cFileName) > 0;
        }
    }
    return 0;
}

/* find_in on dir, then on each folder one below it. */
static int find_near(const char *dir, const char *const *kinds, int n, char *out, size_t cap)
{
    char pattern[PATH_CAP], sub[PATH_CAP];
    WIN32_FIND_DATAA fd;
    if (find_in(dir, kinds, n, out, cap)) return 1;
    _snprintf_s(pattern, sizeof pattern, _TRUNCATE, "%s\\*", dir);
    HANDLE h = port_find_first_file(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int found = 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
        _snprintf_s(sub, sizeof sub, _TRUNCATE, "%s\\%s", dir, fd.cFileName);
        found = find_in(sub, kinds, n, out, cap);
    } while (!found && port_find_next_file(h, &fd));
    FindClose(h);
    return found;
}

/* The first .cue, else the first .gdi, else image.bin (a code image setup made: console_install), in dir or one folder
 * below it; without any, a .iso, .xiso, or .ciso, the same way. Sheets come first everywhere: a .gdi's own track files
 * may be .iso. */
int port_find_image(const char *dir, char *out, size_t cap)
{
    static const char *const sheets[] = {"*.cue", "*.gdi", "image.bin"};
    static const char *const singles[] = {"*.iso", "*.xiso", "*.ciso"};
    return find_near(dir, sheets, 3, out, cap) || find_near(dir, singles, 3, out, cap);
}

int port_verify_assets(const char *assets)
{
    char image[PATH_CAP];
    int own = console_install(NULL, NULL, assets);
    if (own >= 0) return own;
    if (!port_find_image(assets, image, sizeof image))
        return port_install_fail(4, "no disc image (.cue, .gdi, .iso, .xiso or .ciso) in %s", assets);
    int code = check_image(image);
    if (!code) port_log("setup: %s verified\n", image);
    return code;
}

static int make_dirs(const char *path) /* every folder of path */
{
    char p[PATH_CAP];
    strncpy_s(p, sizeof p, path, _TRUNCATE);
    for (char *c = p + 1; *c; c++)
        if ((*c == '\\' || *c == '/') && c[-1] != ':') {
            char keep = *c;
            *c = 0;
            port_create_directory(p, NULL);
            *c = keep;
        }
    return port_create_directory(p, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
}

static int write_text(const char *path, const char *text)
{
    char tmp[PATH_CAP];
    FILE *f = NULL;
    _snprintf_s(tmp, sizeof tmp, _TRUNCATE, "%s.tmp", path);
    if (fopen_s(&f, tmp, "wb") != 0 || !f) return 0;
    int ok = fputs(text, f) >= 0;
    ok = fclose(f) == 0 && ok;
    return ok && port_move_file(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

static void json_escape(const char *s, char *out, size_t cap)
{
    size_t n = 0;
    for (; *s && n + 3 < cap; s++) {
        if (*s == '"' || *s == '\\') out[n++] = '\\';
        out[n++] = *s;
    }
    out[n] = 0;
}

int port_setup(const char *image, const char *work)
{
    FileList *l = (FileList *)calloc(1, sizeof *l);
    char src_dir[PATH_CAP], dst_dir[PATH_CAP], src[2 * PATH_CAP], dst[2 * PATH_CAP], copy[PATH_CAP];
    int code = console_install(image, work, NULL);
    if (code >= 0) {
        free(l);
        return code;
    }
    code = check_image(image);
    if (code || !l) {
        free(l);
        return code ? code : port_install_fail(1, "out of memory");
    }
    list_files(image, l);
    folder_of(image, src_dir, sizeof src_dir);
    _snprintf_s(dst_dir, sizeof dst_dir, _TRUNCATE, "%s\\%s\\", work, ASSETS);
    if (!make_dirs(dst_dir)) code = port_install_fail(1, "cannot create %s", dst_dir);
    for (int i = -1; !code && i < l->n; i++) { /* -1: the image itself (.cue, .gdi, .iso or .ciso) */
        const char *name = i < 0 ? base_of(image) : l->name[i];
        if (strchr(name, ':') || name[0] == '\\' || name[0] == '/' || strstr(name, "..")) {
            code = port_install_fail(1, "the image names a track file outside its folder: %s", name);
            break;
        }
        _snprintf_s(src, sizeof src, _TRUNCATE, "%s%s", src_dir, name);
        _snprintf_s(dst, sizeof dst, _TRUNCATE, "%s%s", dst_dir, name);
        folder_of(dst, copy, sizeof copy);
        port_log("setup: copying %s\n", name);
        port_log_flush();
        if (!make_dirs(copy) || (_stricmp(src, dst) && !port_copy_file(src, dst, FALSE)))
            code = port_install_fail(1, "cannot copy %s to %s (error %lu)", src, dst, GetLastError());
    }
    free(l);
    if (code) return code;
    _snprintf_s(dst, sizeof dst, _TRUNCATE, "%s%s", dst_dir, base_of(image));
    if ((code = check_image(dst)) != 0) return port_install_fail(1, "the copied image %s does not check out", dst);
    return port_install_record(work, "assets/disc");
}

int port_install_record(const char *work, const char *assets)
{
    char version[256], where[PATH_CAP], text[2 * PATH_CAP], dst[PATH_CAP];
    json_escape(port_console.version, version, sizeof version);
    json_escape(assets, where, sizeof where);
    _snprintf_s(text, sizeof text, _TRUNCATE, "{\"version\": \"%s\", \"assets\": \"%s\"}\n", version, where);
    _snprintf_s(dst, sizeof dst, _TRUNCATE, "%s\\installation.json", work);
    if (!write_text(dst, text)) return port_install_fail(1, "cannot write %s", dst);
    port_log("setup: done, %s\n", dst);
    port_log_flush();
    return 0;
}
