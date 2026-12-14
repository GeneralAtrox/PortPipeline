/* Local Xbox already implements split screen. Give each XInput handle its
 * own base pad, leaving profile selection and mission rules to the game.
 * Online rooms route seats independently of this boot-time option. */
#include <string.h>
#include "xbp_hook.h"
#include "port_addon.h"

#define MA_PAD_OWNER 0x4d415044u

static int ma_pads_start(void)
{
    return !strcmp(xbp_disc_digest, MODULE_XBE) && xbp_pads_add(MA_PAD_OWNER);
}

static void ma_pads_stop(void)
{
    xbp_hook_remove(MA_PAD_OWNER);
}

static const PortAddon mechassault_pads = {
    "mechassault_pads", "Local split screen", "Enable a second controller in Local Xbox, including Grinder",
    "Game", 1, 0, NULL, ma_pads_start, ma_pads_stop, NULL
};
