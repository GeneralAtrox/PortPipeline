#include <string.h>
#include "view.h"

int ma_install(void);
void ma_remove(void);

static int ma_online_start(void)
{
    if (strcmp(MODULE_XBE, xbp_disc_digest) || !ma_view_install()) return 0;
    if (ma_install()) return 1;
    ma_view_release();
    return 0;
}

static void ma_online_stop(void)
{
    ma_remove();
    ma_view_release();
}

static const PortAddon mechassault_online = {
    "mechassault_online", "Online multiplayer", "Public Xbox Live and System Link matches",
    "Game", 1, 0, NULL, ma_online_start, ma_online_stop, NULL
};
