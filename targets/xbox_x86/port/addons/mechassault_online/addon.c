#include <string.h>

int ma_install(void);
void ma_remove(void);

static int ma_online_start(void)
{
    return !strcmp(MODULE_XBE,xbp_disc_digest) && ma_install();
}

static const PortAddon mechassault_online = {
    "mechassault_online", "Online multiplayer", "Public Xbox Live and System Link matches",
    "Game", 1, 0, NULL, ma_online_start, ma_remove, NULL
};
