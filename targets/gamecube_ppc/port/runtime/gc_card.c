/* Slot A backing, shared by blank cards, raw images and imported directory entries.
 * Nearest existing: gc_exi.c originally formatted blank cards inside the EXI bus model. */
#include "save_trace.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "gc.h"
#include "base.h"
#include "path_utf8.h"
#include "gc_mod_config.h"
#ifdef GC_LUA_MODS
#include "lua_mods.h"
#endif

#define CARD_NAME "MemoryCardA.raw"
#define CARD_SECTOR 0x2000u
#define GCI_HEADER 0x40u
#define CARD_FIRST_BLOCK 5u
#define CARD_BLOCKS (GC_CARD_SIZE / CARD_SECTOR)
#define CARD_DIR_ENTRIES 127u

static const char *s_spec;
static int s_persist;
static const char *backing = CARD_NAME;

void gc_card_option(const char *spec) { s_spec = spec; }

/* A new card gets a fixed flash ID and format time, so replays see the same card. */
#define CARD_FORMAT_TIME 0x0000004e5f3c2a10ull
static const u8 k_flash_id[12] = {0x47, 0x43, 0x50, 0x48, 0x41, 0x4e, 0x47, 0x52, 0x41, 0x44, 0x45, 0x31};

static void put16(u8 *p, u32 value)
{
    p[0] = (u8)(value >> 8);
    p[1] = (u8)value;
}

static u32 get16(const u8 *p) { return (u32)p[0] << 8 | p[1]; }

/* The CARD SDK's serial scramble: the OSTime at serial[12] seeds a signed LCG. */
static s64 card_rand(s64 rand)
{
    return (s64)((u64)rand * 1103515245u + 12345u) >> 16;
}

static u64 card_time(const u8 *header)
{
    u64 time = 0;
    for (u32 i = 12; i < 20u; i++) time = time << 8 | header[i];
    return time;
}

/* The SRAM flash ID is the one this card was formatted against (as an unlock would set). */
static void card_flash_id(const u8 *data, u8 flash_id[12])
{
    s64 rand = (s64)card_time(data);
    for (u32 i = 0; i < 12u; i++) {
        rand = card_rand(rand);
        flash_id[i] = (u8)(data[i] - (u8)rand);
        rand = card_rand(rand) & 0x7fff;
    }
}

static void card_checksum(const u8 *data, u32 length, u8 *out)
{
    u32 sum = 0, inverse = 0;
    for (u32 i = 0; i < length; i += 2) {
        u32 word = (u32)data[i] << 8 | data[i + 1];
        sum += word;
        inverse += word ^ 0xffffu;
    }
    sum &= 0xffffu;
    inverse &= 0xffffu;
    put16(out, sum == 0xffffu ? 0 : sum);
    put16(out + 2, inverse == 0xffffu ? 0 : inverse);
}

/* As __CARDFormatRegionAsync: block 0 is CARDID (scrambled serial, format time,
 * counterBias, language, DTV status, deviceID 0, size, encode 0 = ANSI), blocks 1-2
 * the directory and its backup, blocks 3-4 the FAT and its backup. */
static void card_format(u8 *data)
{
    u8 *header = data;
    s64 rand = (s64)CARD_FORMAT_TIME;
    memset(data, 0xff, GC_CARD_SIZE);
    for (u32 i = 0; i < 12u; i++) {
        rand = card_rand(rand);
        header[i] = (u8)(k_flash_id[i] + (u8)rand);
        rand = card_rand(rand) & 0x7fff;
    }
    for (u32 i = 0; i < 8u; i++) header[12u + i] = (u8)(CARD_FORMAT_TIME >> (56u - 8u * i));
    memset(header + 20u, 0, 12u);
    memset(header + 0x20u, 0, 6u);
    put16(header + 0x22u, GC_CARD_MBITS);
    card_checksum(header, 0x1fcu, header + 0x1fcu);
    for (u32 i = 0; i < 2u; i++) {
        u8 *directory = header + (1u + i) * CARD_SECTOR;
        u8 *bat = header + (3u + i) * CARD_SECTOR;
        put16(directory + 0x1ffau, i);
        card_checksum(directory, 0x1ffcu, directory + 0x1ffcu);
        memset(bat, 0, CARD_SECTOR);
        put16(bat + 4u, i);
        put16(bat + 6u, CARD_BLOCKS - CARD_FIRST_BLOCK);
        put16(bat + 8u, CARD_FIRST_BLOCK - 1u);
        card_checksum(bat + 4u, CARD_SECTOR - 4u, bat);
    }
}

static int inject_gci(u8 *card, const u8 *gci, u32 len)
{
    const u8 *dir2 = card + 2u * CARD_SECTOR;
    const u8 *bat2 = card + 4u * CARD_SECTOR;
    const u32 blocks = len >= GCI_HEADER ? (len - GCI_HEADER) / CARD_SECTOR : 0;
    const u32 free_blocks = get16(bat2 + 6);
    const u32 first = get16(bat2 + 8) + 1u;
    u32 slot = CARD_DIR_ENTRIES;
    if (!blocks || len != GCI_HEADER + blocks * CARD_SECTOR || get16(gci + 0x38) != blocks ||
        gci[0] == 0xffu || !gci[8] || !memchr(gci + 8, 0, 32) ||
        blocks > free_blocks || first + blocks > CARD_BLOCKS)
        return 0;
    for (u32 i = 0; i < CARD_DIR_ENTRIES; i++) {
        const u8 *entry = dir2 + i * GCI_HEADER;
        if (entry[0] == 0xffu) {
            if (slot == CARD_DIR_ENTRIES) slot = i;
        } else if (!memcmp(entry, gci, 6) && !strncmp((const char *)entry + 8, (const char *)gci + 8, 32)) {
            return 0;
        }
    }
    if (slot == CARD_DIR_ENTRIES) return 0;
    SAVE_TRACE("gamecube", "mount", (const char *)gci + 8, 32, 0, first * CARD_SECTOR, blocks * CARD_SECTOR, "");
    memcpy(card + first * CARD_SECTOR, gci + GCI_HEADER, blocks * CARD_SECTOR);
    for (u32 i = 0; i < 2u; i++) {
        u8 *dir = card + (1u + i) * CARD_SECTOR;
        u8 *bat = card + (3u + i) * CARD_SECTOR;
        u8 *entry = dir + slot * GCI_HEADER;
        memcpy(entry, gci, GCI_HEADER);
        put16(entry + 0x36, first);
        put16(entry + 0x3a, 0xffffu);
        card_checksum(dir, 0x1ffcu, dir + 0x1ffcu);
        for (u32 b = first; b < first + blocks; b++)
            put16(bat + 2u * b, b + 1u == first + blocks ? 0xffffu : b + 1u);
        put16(bat + 6, free_blocks - blocks);
        put16(bat + 8, first + blocks - 1u);
        card_checksum(bat + 4, CARD_SECTOR - 4u, bat);
    }
    if (memcmp(gci, gc_disc_header(), 4))
        port_log("card: warning: GCI game %.4s differs from disc %.4s\n", (const char *)gci,
                 (const char *)gc_disc_header());
    return 1;
}

/* A raw image is valid by geometry. Its directory and FAT are checked by the guest SDK. */
static int mount_file(u8 *card, HANDLE file, const char *path, int allow_raw)
{
    LARGE_INTEGER size;
    DWORD got = 0, length;
    int ok;
    u8 *gci;
    const char *ext = strrchr(path, '.');
    if (!GetFileSizeEx(file, &size) || size.QuadPart < GCI_HEADER || size.QuadPart > GC_CARD_SIZE) return 0;
    length = (DWORD)size.QuadPart;
    if (allow_raw && ext && (!_stricmp(ext, ".raw") || !_stricmp(ext, ".gcp")))
        return length == GC_CARD_SIZE && ReadFile(file, card, length, &got, NULL) && got == length;
    if (!ext || _stricmp(ext, ".gci")) return 0;
    gci = malloc(length);
    if (!gci) return 0;
    ok = ReadFile(file, gci, length, &got, NULL) && got == length && inject_gci(card, gci, length);
    free(gci);
    return ok;
}

static HANDLE open_card_file(const char *path)
{
    return port_create_file(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
}

static int mount_card(u8 *card)
{
    HANDLE file;
    char *list, *path, *comma;
    int ok = 0;
    if (!*s_spec) {
        port_log("card: --card requires an image path\n");
        return 0;
    }
    file = open_card_file(s_spec);
    if (file != INVALID_HANDLE_VALUE) { /* A single existing path may itself contain commas. */
        ok = mount_file(card, file, s_spec, 1);
        CloseHandle(file);
        if (!ok) port_log("card: invalid or unsupported image %s\n", s_spec);
        return ok;
    }
    if (!strchr(s_spec, ',')) {
        port_log("card: could not open %s\n", s_spec);
        return 0;
    }
    list = malloc(strlen(s_spec) + 1);
    if (!list) return 0;
    memcpy(list, s_spec, strlen(s_spec) + 1);
    for (path = list; path; path = comma) {
        comma = strchr(path, ',');
        if (comma) *comma++ = 0;
        file = open_card_file(path);
        ok = file != INVALID_HANDLE_VALUE && mount_file(card, file, path, 0);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        if (!ok) {
            port_log("card: could not import GCI %s\n", path);
            break;
        }
    }
    free(list);
    return ok;
}

int gc_card_open(u8 *data, u8 flash_id[12], const char **label)
{
    const char *dir = host_arg("--save-dir");
    s_persist = !s_spec || (dir && *dir);
    if (dir && *dir) host_set_save_dir(dir);
#ifdef GC_LUA_MODS
    const char *profile = mod_profile();
    if (profile) {
        static char isolated[64];
        snprintf(isolated, sizeof isolated, "profiles\\%s\\" CARD_NAME, profile);
        backing = isolated;
        port_log("card: isolated %s\n", backing);
        if (s_persist && host_save_read(backing, data, GC_CARD_SIZE) == 1) {
            *label = backing;
            card_flash_id(data, flash_id);
            return 1;
        }
    }
#endif
    if (s_spec) {
        card_format(data);
        if (!mount_card(data)) return 0;
        *label = "mounted Slot A";
        port_log("card: mounted %s (%s)\n", s_spec, s_persist ? "save-dir backing" : "in memory");
    } else {
        if (host_save_read(CARD_NAME, data, GC_CARD_SIZE) != 1) card_format(data);
        *label = CARD_NAME;
    }
    if (s_persist && strcmp(backing, CARD_NAME) && !gc_card_save(data)) return 0;
    card_flash_id(data, flash_id);
    return 1;
}

int gc_card_save(const u8 *data)
{
    return !s_persist || host_save_write(backing, data, GC_CARD_SIZE);
}

/* Route add-on metadata through the same atomic save API as the card. The
 * game may open its selector before EXI has lazily mounted the card. */
int gc_card_sidecar(const char *leaf, void *data, u32 size, int write)
{
    const char *dir = host_arg("--save-dir");
    char path[MAX_PATH];
    int n;
    if (!leaf || !*leaf || strpbrk(leaf, "/\\:") || !strcmp(leaf, ".") ||
        !strcmp(leaf, "..") || strlen(leaf) <= 5 || _stricmp(leaf + strlen(leaf) - 5, ".json") || !data || !size) return 0;
    if (dir && *dir) host_set_save_dir(dir);
    else if (s_spec || host_arg("--card")) return 0;
#ifdef GC_LUA_MODS
    const char *profile = mod_profile();
    if (profile) n = snprintf(path, sizeof path, "profiles\\%s\\%s", profile, leaf);
    else
#endif
        n = snprintf(path, sizeof path, "%s", leaf);
    if (n <= 0 || n >= (int)sizeof path) return 0;
    return (write ? host_save_write(path, data, size) : host_save_read(path, data, size)) == 1;
}
