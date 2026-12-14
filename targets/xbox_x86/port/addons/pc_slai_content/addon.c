/* Phantom Crash Europe v4. Converted data is optional and stays local. */
#include "xbp.h"
#include "native_game.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "xbp_d3d.h"
#include "xbp_hook.h"

#define ARENA_OWNER 0x5043534cu

typedef struct ArenaFile {
    const char *name, *header;
    u32 size;
    u8 *data;
} ArenaFile;

/* Both packs have unpaletted DXT textures. All descriptors precede the
 * first payload at 384. Pin the complete descriptor area, including offsets. */
static ArenaFile arena_files[] = {
    {"choco_tex.bin", "b387c1283264953bc515cbe0326b2de77424b9fcfd396b99a536827ba81652dc", 1003904, NULL},
    {"choco_night_tex.bin", "28d0257a8a4008706be6e282c3b11fa154779f42332074054abcef97cb12f85b", 323968, NULL}
};

static int arena_hash(const void *data, size_t size, const char *want)
{
    char got[65];
    return data && xbp_sha256(data, size, got) && !strcmp(got, want);
}

static int arena_tables(void)
{
    return arena_hash(xbp_ram(0x2212acu, 32), 32, "5c6e3ce326ff2f16c998f46e5cb6342c914c5be73d52edd0fedbc06b248a7cb3") &&
           arena_hash(xbp_ram(0x2212ccu, 32), 32, "d1fd7faf5cf4e43fffc0ac4e30f7b3194fdb48c0bbdf59eb1fa1b5f72f28e3df");
}

static int arena_path(char *path, const ArenaFile *file)
{
    int n = snprintf(path, MAX_PATH, "%s\\mods\\slai\\%s", host_data_folder(), file->name);
    return n >= 0 && n < MAX_PATH;
}

/* The native default is usable without an optional content installation.
 * A partial installation must still reach the integrity checks and fail closed. */
static int arena_available(void)
{
    char path[MAX_PATH];
    for (unsigned i = 0; i < _countof(arena_files); i++)
        if (arena_path(path, &arena_files[i]) && GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return 1;
    return 0;
}

static int arena_load(ArenaFile *file, char digest[65])
{
    char path[MAX_PATH];
    FILE *f = NULL;
    if (!arena_path(path, file) || fopen_s(&f, path, "rb")) return 0;
    file->data = malloc(file->size);
    int ok = file->data && fread(file->data, 1, file->size, f) == file->size && fgetc(f) == EOF && !ferror(f);
    fclose(f);
    return ok && arena_hash(file->data, 384, file->header) && xbp_sha256(file->data, file->size, digest);
}

static int arena_mount(const ArenaFile *file, const char *digest)
{
    char path[96];
    XbpDiscEnt entry;
    sprintf_s(path, sizeof path, "Media\\texture\\%s", file->name);
    if (!xbp_disc_find(path, &entry) || entry.size != file->size ||
        !xbp_disc_hook_add(ARENA_OWNER, path, file->data, file->size)) return 0;
    /* Check the same redirected extent and bytes the guest will read. */
    u32 size = 0;
    u8 *probe = xbp_disc_slurp(path, &size);
    int ok = size == file->size && arena_hash(probe, size, digest);
    free(probe);
    if (ok) port_log("pc_slai_content: mounted %s %s\n", path, digest);
    return ok;
}

static void arena_check(XbCpu *cpu, u32 addr, void *ctx)
{
    (void)cpu;
    (void)ctx;
    if (!arena_tables()) xbp_stop("pc_slai_content", "arena tables changed before load", addr);
}

static void arena_stop(void)
{
    xbp_hook_remove(ARENA_OWNER);
    for (unsigned i = 0; i < _countof(arena_files); i++) {
        free(arena_files[i].data);
        arena_files[i].data = NULL;
    }
}

static int arena_start(char profile[65])
{
    /* Canonical v1 manifest: fixed domain and XBE, then two NUL-terminated
     * lowercase SHA-256 strings in day, night order. No filenames from input. */
    static const char domain[] = "504C0001:pc_slai_content:v1:" MODULE_XBE;
    char manifest[sizeof domain + 2 * 65];
    const char *error = "unsupported executable or training tables";
    if (strcmp(xbp_disc_digest, MODULE_XBE) || !arena_tables()) goto fail;
    memcpy(manifest, domain, sizeof domain);
    error = "expected matching day and night training textures in mods/slai";
    for (unsigned i = 0; i < _countof(arena_files); i++)
        if (!arena_load(&arena_files[i], manifest + sizeof domain + i * 65)) goto fail;
    if (!xbp_sha256(manifest, sizeof manifest, profile)) goto fail;
    error = "cannot bind training arena";
    if (!xbp_hook_add(ARENA_OWNER, 0x6e040u, arena_check, NULL, NULL, NULL)) goto fail;
    for (unsigned i = 0; i < _countof(arena_files); i++)
        if (!arena_mount(&arena_files[i], manifest + sizeof domain + i * 65)) goto fail;
    return 1;
fail:
    arena_stop();
    /* Never continue a requested mod session against a retail profile. */
    /* There is no guest CPU or PCR for xbp_stop to trace yet. */
    port_log("STOP pc_slai_content: %s\n", error);
    port_exit("pc_slai_content", 3);
    return 0;
}

#include "chips.h"
#include "profile.h"
#include "gameplay.h"
#include "controls.h"
#include "visuals.h"
#include "stats.h"
