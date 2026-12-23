/* The Xbox 360 kit's launcher contract (base/install.c, console.h console_install; Base docs/port-contract.md):
 *
 *   xbox_run.exe --setup-only --no-dialog --data-directory WORK --disc SOURCE
 *       SOURCE is the player's own copy of the game: a disc image (.iso, any XGD partition layout), an Xbox Live Arcade
 *       package (STFS: LIVE, PIRS or CON), or a folder of the game's files (or its default.xex). Setup checks that its
 *       default.xex is one this build takes (xb_xex_check.h, the check boot makes: title and media, or any pressing the
 *       game's xb_regions.h lists), decrypts and expands it, checks the image's SHA-256 against the one this build was
 *       made for, copies every file of the game into WORK\assets\data, writes WORK\assets\image.bin, checks what it
 *       wrote, then WORK\installation.json last.
 *   xbox_run.exe --assets WORK\assets --verify-assets
 *       checks image.bin's SHA-256 and data\default.xex, as boot does.
 *   xbox_run.exe --assets WORK\assets [--data-directory USERDATA]
 *       plays: the host finds image.bin (port_find_image) and passes it as --disc, which xb_main.c reads as --image with
 *       this build's entry point and data\ as the game's files.
 *
 * Exit codes as base/install.c: 4 the source is missing or unreadable, 5 it is another game or version, 1 anything else
 * (no room, a copy that failed). The XEX master key: the retail key is built in (xb_retail_key.h, written at build
 * time from the kit's git-ignored config.local.json or DP_XEX_RETAIL_KEY, so it is in no committed file), then the
 * development key (zeros). The player supplies only the game. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "x360_setup.h"
#include "console.h"
#include "region_guard.h"
#include "path_utf8.h"
#include "host.h"
#include "xb_game.h"
#include "xb_xex_check.h"

/* The title's own DLLs a play run maps beside image.bin as NAME.bin (xb_modules.h, XB_GUEST_MODULES in xb_game.h). */
typedef struct { const char *name; u32 base, size, entry, exports; } Module;
#ifdef XB_GUEST_MODULES
static const Module modules[] = {XB_GUEST_MODULES};
#define MODULE_COUNT ((unsigned)(sizeof modules / sizeof modules[0]))
#else
static const Module modules[1] = {{0}};
#define MODULE_COUNT 0u
#endif

#if defined(__has_include)
#if __has_include("xb_retail_key.h")
#include "xb_retail_key.h" /* static const u8 xb_retail_key[16] */
#define XB_HAVE_RETAIL_KEY 1
#endif
#endif

int xb_verify_media(const char *image, u32 entry, void **guard);

#define PATH_CAP 2048

typedef struct { u8 *buf; size_t len, cap; } Mem;
typedef struct { FILE *f; u64 done, next_log, total; } Out;

static int to_mem(void *ctx, const u8 *p, size_t n)
{
    Mem *m = (Mem *)ctx;
    if (n > m->cap - m->len) return 0;
    memcpy(m->buf + m->len, p, n);
    m->len += n;
    return 1;
}

static int to_file(void *ctx, const u8 *p, size_t n)
{
    Out *o = (Out *)ctx;
    return fwrite(p, 1, n, o->f) == n;
}

static int make_dirs(const char *path)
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

static int safe_name(const char *p)
{
    if (!*p || strchr(p, ':') || *p == '\\' || *p == '/') return 0;
    for (const char *c = p; *c;) {
        const char *end = c + strcspn(c, "\\/");
        if (end - c == 2 && c[0] == '.' && c[1] == '.') return 0;
        c = *end ? end + 1 : end;
    }
    return 1;
}

/* A file of the source read whole into m. 1, or 0 */
static int read_whole(XsSource *s, const char *name, Mem *m)
{
    int i = xs_find(s, name);
    if (i < 0) return 0;
    const XsEntry *e = &s->e[i];
    m->buf = NULL, m->len = 0, m->cap = (size_t)e->size;
    if (e->size < 24 || e->size > XB_XEX_MAX || !(m->buf = (u8 *)malloc(m->cap)) || !xs_stream(s, e, to_mem, m) || m->len != m->cap) {
        free(m->buf);
        m->buf = NULL;
        return 0;
    }
    return 1;
}

static int load_keys(u8 keys[2][16])
{
    int nkeys = 0;
#ifdef XB_HAVE_RETAIL_KEY
    memcpy(keys[nkeys++], xb_retail_key, 16);
#else
    port_log("setup: this build has no Xbox 360 retail key (xb_retail_key.h was not there when it was built)\n");
#endif
    memset(keys[nkeys++], 0, 16);
    return nkeys;
}

/* default.xex from the source, checked to be this game, made into image.bin's bytes. 0, 4 or 5 (said why). */
static int game_image(XsSource *s, u8 **img, u32 *size, XsVars *vars)
{
    char why[600], supported[128], hex[65];
    u32 entry = 0, load = 0;
    int code;
    Mem m = {NULL, 0, 0};
    if (xs_find(s, "default.xex") < 0) {
        xb_xex_supported(supported, sizeof supported);
        return port_media_mismatch("a disc or package with no default.xex", supported);
    }
    if (!read_whole(s, "default.xex", &m)) return port_media_fail(4, "Cannot read default.xex from %s.", s->root);
    if ((code = xb_xex_check(m.buf, m.len)) != 0) {
        free(m.buf);
        return code;
    }
    u8 keys[2][16];
    int nkeys = load_keys(keys);
    code = xs_xex_image(m.buf, m.len, (const u8(*)[16])keys, nkeys, img, size, &entry, &load, vars, why, sizeof why);
    SecureZeroMemory(keys, sizeof keys);
    free(m.buf);
    if (code) return port_media_fail(code, "default.xex of %s cannot be read: %s.", s->root, why);
    if (!port_sha256_hex(*img, *size, hex)) return port_media_fail(1, "Cannot hash the game's image.");
    port_log("setup: default.xex accepted, image SHA-256 %s, entry %08X\n", hex, entry);
    if (strcmp(hex, xb_expected_sha256) || entry != xb_expected_entry) {
        free(*img);
        *img = NULL;
        return port_media_fail(5, "This copy's default.xex (image SHA-256 %.16s...) is another version of the game than this build of %s "
                               "supports (%.16s...).", hex, port_console.game, xb_expected_sha256);
    }
    return 0;
}

static int write_image(const char *assets, const char *name, const u8 *img, u32 size)
{
    char tmp[PATH_CAP], dst[PATH_CAP];
    _snprintf_s(tmp, sizeof tmp, _TRUNCATE, "%s\\%s.tmp", assets, name);
    _snprintf_s(dst, sizeof dst, _TRUNCATE, "%s\\%s", assets, name);
    FILE *f = port_fopen(tmp, "wb");
    int ok = f && fwrite(img, 1, size, f) == size;
    if (f) ok = fclose(f) == 0 && ok;
    return ok && port_move_file(tmp, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

/* Every file of the source into data, as the disc names them. 0, or 1 (said why). */
static int copy_files(XsSource *s, const char *data)
{
    char src[PATH_CAP], dst[PATH_CAP];
    u64 total = 0, done = 0, next = 0;
    unsigned files = 0, copied = 0;
    for (unsigned i = 0; i < s->n; i++)
        if (!s->e[i].dir) total += s->e[i].size, files++;
    ULARGE_INTEGER free_bytes;
    wchar_t *wide = port_wide(data);
    if (wide && GetDiskFreeSpaceExW(wide, &free_bytes, NULL, NULL) && free_bytes.QuadPart < total + (256ull << 20)) {
        free(wide);
        return port_install_fail(1, "not enough free space for the game's files: %.1f GB needed, %.1f GB free", total / 1073741824.0,
                                 free_bytes.QuadPart / 1073741824.0);
    }
    free(wide);
    port_log("setup: copying %u files, %.1f GB\n", files, total / 1073741824.0);
    for (unsigned i = 0; i < s->n; i++) {
        const XsEntry *e = &s->e[i];
        if (!safe_name(e->path)) return port_install_fail(1, "the source names a file outside its folder: %s", e->path);
        _snprintf_s(dst, sizeof dst, _TRUNCATE, "%s\\%s", data, e->path);
        if (e->dir) {
            if (!make_dirs(dst)) return port_install_fail(1, "cannot create %s", dst);
            continue;
        }
        char *slash = strrchr(dst, '\\');
        *slash = 0;
        int ok = make_dirs(dst);
        *slash = '\\';
        if (ok && s->kind == XS_FOLDER) {
            _snprintf_s(src, sizeof src, _TRUNCATE, "%s\\%s", s->root, e->path);
            ok = port_copy_file(src, dst, FALSE);
        } else if (ok) {
            Out o = {port_fopen(dst, "wb"), 0, 0, 0};
            ok = o.f && xs_stream(s, e, to_file, &o);
            if (o.f) ok = fclose(o.f) == 0 && ok;
        }
        if (!ok) return port_install_fail(1, "cannot copy %s to %s (error %lu)", e->path, dst, GetLastError());
        done += e->size, copied++;
        if (done >= next || copied == files) {
            port_log("setup: %u of %u files, %.1f of %.1f GB\n", copied, files, done / 1073741824.0, total / 1073741824.0);
            port_log_flush();
            next = done + (512ull << 20);
        }
    }
    return 0;
}

/* Each title DLL made into NAME.bin beside image.bin, its kernel variables the game's own. 0, or 4/5/1 (said why). */
static int module_images(XsSource *s, XsVars *vars, const char *assets)
{
    char why[600], name[300];
    u8 keys[2][16];
    int nkeys = load_keys(keys), code = 0;
    vars->fixed = 1;
    for (unsigned i = 0; !code && i < MODULE_COUNT; i++) {
        const Module *mod = &modules[i];
        Mem m = {NULL, 0, 0};
        u8 *img = NULL;
        u32 size = 0, entry = 0, load = 0;
        if (!read_whole(s, mod->name, &m)) {
            code = port_media_fail(4, "Cannot read the game's %s from %s.", mod->name, s->root);
            break;
        }
        code = xs_xex_image(m.buf, m.len, (const u8(*)[16])keys, nkeys, &img, &size, &entry, &load, vars, why, sizeof why);
        free(m.buf);
        if (code) code = port_media_fail(code, "%s of %s cannot be read: %s.", mod->name, s->root, why);
        else if (size != mod->size || load != mod->base || entry != mod->entry)
            code = port_media_fail(5, "%s is another version than this build of %s supports.", mod->name, port_console.game);
        _snprintf_s(name, sizeof name, _TRUNCATE, "%s.bin", mod->name);
        if (!code && !write_image(assets, name, img, size)) code = port_install_fail(1, "cannot write %s\\%s", assets, name);
        if (!code) port_log("setup: %s, %u bytes at %08X\n", name, size, load);
        free(img);
    }
    SecureZeroMemory(keys, sizeof keys);
    return code;
}

static int verify(const char *assets)
{
    char image[PATH_CAP], data[PATH_CAP], xex[PATH_CAP];
    void *guard = NULL;
    _snprintf_s(image, sizeof image, _TRUNCATE, "%s\\image.bin", assets);
    _snprintf_s(data, sizeof data, _TRUNCATE, "%s\\data", assets);
    _snprintf_s(xex, sizeof xex, _TRUNCATE, "%s\\default.xex", data);
    DWORD a = port_file_attributes(xex);
    if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_DIRECTORY))
        return port_install_fail(4, "the game's files are missing from %s", data);
    for (unsigned i = 0; i < MODULE_COUNT; i++) {
        _snprintf_s(xex, sizeof xex, _TRUNCATE, "%s\\%s.bin", assets, modules[i].name);
        FILE *f = port_fopen(xex, "rb");
        __int64 size = f && !_fseeki64(f, 0, SEEK_END) ? _ftelli64(f) : -1;
        if (f) fclose(f);
        if (size != (__int64)modules[i].size) return port_install_fail(4, "%s is missing or damaged", xex);
    }
    if (_putenv_s("XB_GAME_DIR", data)) return port_install_fail(1, "cannot set XB_GAME_DIR");
    int code = xb_verify_media(image, xb_expected_entry, &guard);
    if (!code) {
        CloseHandle((HANDLE)guard);
        port_log("setup: %s verified\n", assets);
    }
    return code;
}

static int setup(const char *source, const char *work)
{
    char why[600], assets[PATH_CAP], data[PATH_CAP];
    XsSource s;
    u8 *img = NULL;
    u32 size = 0;
    XsVars vars = {NULL, 0, 0, 0};
    port_log("setup: %s from %s\n", port_console.game, source);
    port_log_flush();
    int code = xs_open(&s, source, why, sizeof why);
    if (code) return port_install_fail(code, "%s", why);
    port_log("setup: %s, %u entries\n", s.kind == XS_FOLDER ? "a folder" : s.kind == XS_DISC ? "a disc image" : "an STFS package", s.n);
    code = game_image(&s, &img, &size, &vars);
    _snprintf_s(assets, sizeof assets, _TRUNCATE, "%s\\assets", work);
    _snprintf_s(data, sizeof data, _TRUNCATE, "%s\\data", assets);
    if (!code && !make_dirs(data)) code = port_install_fail(1, "cannot create %s", data);
    if (!code) code = copy_files(&s, data);
    if (!code) code = module_images(&s, &vars, assets);
    xs_close(&s);
    free(vars.v);
    if (!code && !write_image(assets, "image.bin", img, size)) code = port_install_fail(1, "cannot write %s\\image.bin", assets);
    free(img);
    if (code) return code;
    if ((code = verify(assets)) != 0) return port_install_fail(1, "the installed files in %s do not check out", assets);
    return port_install_record(work, "assets");
}

/* A play run's --disc (base/host_main.cpp passes the image.bin it found in --assets): the image, this build's entry point
 * and the game's files beside it, unless the command line named them (--image, --entry, --game-dir) */
void xb_assets_run(const char *image_bin, const char **image, u32 *entry)
{
    static char data[PATH_CAP];
    if (!*image) *image = image_bin;
    if (!*entry) *entry = xb_expected_entry;
    const char *slash = strrchr(image_bin, '\\'), *fwd = strrchr(image_bin, '/');
    if (fwd > slash) slash = fwd;
    _snprintf_s(data, sizeof data, _TRUNCATE, "%.*sdata", slash ? (int)(slash - image_bin + 1) : 0, image_bin);
    if (!host_arg("--game-dir") && _putenv_s("XB_GAME_DIR", data)) port_log("setup: cannot set XB_GAME_DIR to %s\n", data);
}

int console_install(const char *image, const char *work, const char *assets)
{
    if (image && work) return setup(image, work);
    if (assets) return verify(assets);
    return -1;
}
