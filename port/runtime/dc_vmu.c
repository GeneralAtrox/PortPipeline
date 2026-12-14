/* Address both Maple and the backup SDK through the same copy-on-write
 * profile. File names (including the profile) remain visible to session.c.
 * A failed profile mount must never fall back to retail writes. */
#include <windows.h>
#include <bcrypt.h>
#include <string.h>
#include "dc_vmu.h"
#include "dc_rewind.h"
#include "port_addon.h"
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
