/* This unit sees the generated game types. Keep game-specific includes out
 * of display, audio and Maple code shared by every Dreamcast build. */
#include "game.h"
#include "platform.h"
#include "port_addon.h"
#include "game_log.h"
#include "tx/tx_rt.h"
#include "netplay.h"
#include "sh4_context.h"
#include "dc_native_c.h"

#if defined(g_charSelect) && defined(g_menuPads) && defined(g_playerMasks) && defined(g_buttonActionBits)
#include "../../targets/dreamcast_sh4/runtime/powerstone2_addons.h"
#endif

/* Dynamite Cop (Europe) redirects the memory-card screen to player select.
 * That screen normally loads the two resident motion banks (7 and 3). Run
 * the guest's own loader before select loads its character-specific bank.
 * The directory is guest state, so the same test works on late-join replay. */
static void room_motions(u32 target, void *arg)
{
    (void)target;
    (void)arg;
    NpSession *room = np_current();
    u32 len = 0;
    const u8 *setup = room ? np_setup(room, &len) : NULL;
    if (!setup || len != 4 || setup[0] != 'D' || setup[1] != 'C') return;
    const u32 *directory = (const u32 *)(uintptr_t)(PORT_IMAGE_BASE + 0x371364u);
    if (directory[0x107] && directory[0x384]) return;
    PortCodeFn load = port_code_function(PORT_IMAGE_BASE + 0x7d6b4u);
    if (!load) return;
    Sh4Context saved;
    sh4_context_save(&saved);
    load();
    sh4_context_load(&saved);
}

int dc_game_register(void)
{
    static const char *const boots[] = PORT_BOOT_SHA256;
    /* Dynamite Cop's Europe and USA boot files share every code byte the hook touches (docs/DISC_REGIONS.md:
     * only two save names and one mov on the non-VGA path differ). Registration precedes disc selection, so
     * bind these offsets only when every boot this build accepts is one of them. */
    static const char *const room_boots[] = {"99a687d40aba3cdc22686e59df42f3e267a89b262a60c8bba5928e69a84fe357",
                                             "e4bbd9a753532baf55ed4b44fa53930f1a765d5d3df726a0811cf272317aab5d"};
    int room = boots[0][0] != 0;
    for (unsigned i = 0; room && boots[i][0]; ++i)
        room = !strcmp(boots[i], room_boots[0]) || !strcmp(boots[i], room_boots[1]);
    /* Native C in place of the call's function has no translated call to hook. */
    if (room && !dc_native_c_contains(PORT_IMAGE_BASE + 0x6ebc0u)) port_hook_call(PORT_IMAGE_BASE + 0x6ebc0u, room_motions, NULL, NULL);
#if defined(g_charSelect) && defined(g_menuPads) && defined(g_playerMasks) && defined(g_buttonActionBits)
    if (!strcmp(PORT_GAME_ID, "powerstone2") && !port_game_addons.n) return ps_register();
#endif
    return 1;
}
