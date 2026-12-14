/* This unit sees the generated game types. Keep game-specific includes out
 * of display, audio and Maple code shared by every Dreamcast build. */
#include "game.h"
#include "platform.h"
#include "port_addon.h"
#include "game_log.h"
#include "tx/tx_rt.h"

#if defined(g_charSelect) && defined(g_menuPads) && defined(g_playerMasks) && defined(g_buttonActionBits)
#include "../../targets/dreamcast_sh4/runtime/powerstone2_addons.h"
#endif

int dc_game_register(void)
{
#if defined(g_charSelect) && defined(g_menuPads) && defined(g_playerMasks) && defined(g_buttonActionBits)
    if (!strcmp(PORT_GAME_ID, "powerstone2") && !port_game_addons.n) return ps_register();
#endif
    return 1;
}
