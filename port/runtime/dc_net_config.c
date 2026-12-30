/* Dreamcast netplay's room setup: the identity digests, the headless test options, and the add-ons' memory when a
 * room restarts from the first blank. */
#include <windows.h>
#include <bcrypt.h>
#include <stdlib.h>
#include <string.h>
#include "port.h"
#include "platform.h"
#include "port_addon.h"
#include "host.h"
#include "dc_net_config.h"
#include "dc_rate.h"

int dc_net_digests(NpConfig *config)
{
    BCRYPT_ALG_HANDLE sha;
    config->sim_hz = dc_rate_hz();
    u32 size, mask = port_addons_net_mask();
    const u8 *data = port_boot_image(&size);
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&sha, BCRYPT_SHA256_ALGORITHM, NULL, 0))) return 0;
    int ok = BCRYPT_SUCCESS(BCryptHash(sha, NULL, 0, (PUCHAR)PORT_GAME_ID, sizeof PORT_GAME_ID, config->digest, NET_DIGEST)) &&
             BCRYPT_SUCCESS(BCryptHash(sha, NULL, 0, (PUCHAR)data, size, config->code_digest, NET_DIGEST)) &&
             BCRYPT_SUCCESS(BCryptHash(sha, NULL, 0, (PUCHAR)&mask, sizeof mask, config->mod_digest, NET_DIGEST));
    BCryptCloseAlgorithmProvider(sha, 0);
    return ok;
}

void dc_net_test_options(NpConfig *config, u32 *plant)
{
    const char *v;
    if (!host_headless()) return;
    if ((v = host_arg("--net-plant")) != NULL) *plant = (u32)strtoul(v, NULL, 10);
    if ((v = host_arg("--net-loss")) != NULL) {
        char *end;
        unsigned long loss = strtoul(v, &end, 10);
        if (*v < '0' || *v > '9' || *end || loss > 100)
            port_exit("invalid --net-loss (expected 0..100 percent)", PORT_EXIT_FAILED);
        config->test_loss = (int)loss;
    }
    if ((v = host_arg("--net-lag")) != NULL) config->test_lag = atoi(v);
    if ((v = host_arg("--net-jitter")) != NULL) {
        char *end;
        unsigned long ms = strtoul(v, &end, 10);
        if (*v < '0' || *v > '9' || *end || ms > 1000)
            port_exit("invalid --net-jitter (expected 0..1000 ms)", PORT_EXIT_FAILED);
        config->test_jitter = (int)ms;
    }
}

/* The first blank was captured with whatever add-ons this peer booted with. Where the extra RAM holds only their data,
 * clear it and let the active ones set it up again, so peers that changed add-ons since boot agree. Where game.json
 * move_tables put the game's own tables there (PORT_EXTRA_RAM_GAME), the restored first blank is the game's state:
 * clearing it lost what boot wrote there (Power Stone 2: a fighter pack copied to guest address 0 at tick 3720). */
void dc_net_clean_extra(void)
{
#if PORT_EXTRA_RAM
#if !PORT_EXTRA_RAM_GAME
    memset((void *)(uintptr_t)GUEST_EXTRA_BASE, 0, GUEST_RAM_SIZE);
#endif
    port_addons_reset();
#endif
}
