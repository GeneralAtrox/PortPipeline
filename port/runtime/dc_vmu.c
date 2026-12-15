/* Address both Maple and the backup SDK through the same copy-on-write
 * profile. File names (including the profile) remain visible to session.c.
 * A failed profile mount must never fall back to retail writes. */
#include <windows.h>
#include <bcrypt.h>
#include <string.h>
#include "dc_vmu.h"
#ifdef PORT_LUA_MODS
#include "lua_mods.h"
#endif
#include "dc_rewind.h"
#include "port_addon.h"
#include "session.h"
#include "../sdk/vmu_flash.h"
#pragma comment(lib, "bcrypt.lib")

static char profile[32];

const int dc_private_vmus_default = 0;
#pragma comment(linker, "/alternatename:_dc_private_vmus=_dc_private_vmus_default")

void dc_vmu_profile(void)
{
    const char *names[PORT_ADDONS_MAX];
    char key[PORT_ADDONS_MAX * 56];
    unsigned n = 0, used = 0;
    profile[0] = '\0';
    for (unsigned i = 0; i < port_game_addons.n; i++) {
        const PortAddon *a = port_game_addons.items[i];
        if (!(a->flags & PORT_ADDON_SAVE_ISOLATED) || !port_addon_enabled(a->name)) continue;
        unsigned k = n++;
        while (k && strcmp(names[k - 1], a->name) > 0) {
            names[k] = names[k - 1];
            k--;
        }
        names[k] = a->name;
    }
#ifdef PORT_LUA_MODS
    if (!n && mod_profile() && !host_arg("--save-dir")) {
        sprintf_s(profile, sizeof profile, "profiles/%s/", mod_profile());
        return;
    }
#endif
    if (!n) return;
    for (unsigned i = 0; i < n; i++) {
        unsigned len = (unsigned)strlen(names[i]) + 1;
        memcpy(key + used, names[i], len);
        used += len;
    }
    BCRYPT_ALG_HANDLE provider;
    UCHAR hash[32];
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA256_ALGORITHM, NULL, 0)))
        goto fail;
    NTSTATUS status = BCryptHash(provider, NULL, 0, (PUCHAR)key, used, hash, sizeof hash);
    BCryptCloseAlgorithmProvider(provider, 0);
    if (!BCRYPT_SUCCESS(status)) goto fail;
    sprintf_s(profile, sizeof profile, "profiles/%02x%02x%02x%02x/", hash[0], hash[1], hash[2], hash[3]);
    port_log("vmu: isolated profile %s\n", profile);
    return;
fail:
    profile[0] = '!';
    port_log("vmu: isolated profile unavailable, writes disabled\n");
}

/* Session save names have 32 bytes including NUL. Keep the socket and
 * extension (A1.bin) inside a profile. The retail filename never changes. */
static void card_path(char file[64], const char *name)
{
    const char *leaf = *profile && !strncmp(name, "vmu_save_", 9) ? name + 9 : name;
    sprintf_s(file, 64, "%s%s", profile, leaf);
}

int dc_vmu_read(const char *name, void *data, u32 size)
{
    if (np_current()) { /* online: every peer starts from the same blank card, never its own files */
        session_save_read(name, data, size, 0); /* a replay of the run gets the blank card too */
        return 0;
    }
    if (*profile && *profile != '!') {
        char file[64];
        card_path(file, name);
        int got = host_save_read(file, data, size);
        if (got) return got;
    }
    return host_save_read(name, data, size);
}

int dc_vmu_write(const char *name, const void *data, u32 size)
{
    char file[64];
    if (np_current()) return 1; /* room VMU changes never reach a player's files */
    if (*profile == '!') return 0;
    card_path(file, name);
    dc_rewind_barrier();
    return host_save_write(file, data, size);
}

/* A socket's (0 A1 .. 7 D2) card image: the player's file offline, a blank card in memory online (dc_vmu_read), and
 * loaded again each time play goes online or offline, so a room never sees a player's saves and the saves come back
 * untouched after it. *online is what the image holds (-1: nothing yet). 0: kept; 1: loaded; 2: loaded, its root
 * block fixed (worth writing back). tag starts the log's lines. */
int dc_vmu_follow(u32 socket, u8 *image, int *online, const char *tag)
{
    char name[16] = "vmu_save_A1.bin";
    int now = np_current() != NULL, got, fixed = 0;
    char where = (char)('A' + socket / 2u);
    if (*online == now) return 0;
    name[9] = where, name[10] = (char)('1' + socket % 2u);
    if (*online >= 0)
        port_log("%s: %c%u: %s\n", tag, where, 1u + socket % 2u,
                 now ? "online play: a blank card in memory, the player's file kept as it is" : "offline: the player's card again");
    *online = now;
    got = dc_vmu_read(name, image, VMFS_SIZE);
    if (got != 1 || !vmfs_formatted(image)) {
        vmfs_format(image);
        if (now) {
            /* A room's blank card must match on every peer. vmfs_format stamps the root block from the clock
             * when the room opens: a host uses the room's virtual clock after restart, while a guest joining
             * from the room list still uses its wall clock. Stamp every peer's room card with the host's
             * fixed date: 2000-01-01 12:00:00 (Saturday) in BCD at +0x30 of the root block. */
            static const u8 room_date[8] = {0x20, 0x00, 0x01, 0x01, 0x12, 0x00, 0x00, 0x06};
            memcpy(image + (VMFS_BLOCKS - 1u) * VMFS_BLOCK + 0x30u, room_date, sizeof room_date);
        }
        port_log("%s: %c%u: a blank card%s\n", tag, where, 1u + socket % 2u,
                 got < 0 ? " (not kept: a --fixed-clock run without --save-dir)" : "");
    } else {
        fixed = vmfs_fix_root(image);
    }
    port_log("%s: %c%u: memory card, %u of %u blocks free\n", tag, where, 1u + socket % 2u, vmfs_free(image),
             VMFS_USER_BLOCKS);
    return 1 + !!fixed;
}
