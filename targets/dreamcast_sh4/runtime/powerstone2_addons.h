/* EU Original mode, adapted from the integration's player_defaults.c
 * and select_quit.c. Observe retail calls after their normal return so
 * disabling an add-on leaves the generated entry and R0 untouched. */
#include "dc_rewind_region.h"
#define PAUSE_LIST 7
static GameObj *sq_menu;

static void default_players(u32 addr, void *arg)
{
    (void)addr;
    (void)arg;
    u32 humans = 1;
    for (s32 i = 1; i < PLAYER_SLOTS; i++) {
        if (fn_8c101e84(i)) humans |= 1u << i;
        else {
            g_charSelect.slots[i].unknown_00 = MSEL_KIND_CPU;
            g_charSelect.slots[i].unknown_10 = 2; /* random */
        }
    }
    game_log_line("player select: human slots %x, the rest Com on Random", humans);
}

/* The pause menu variant fn_8c040560 picks for the game type, or -1 (no pause menu there). */
static s32 variant(void)
{
    switch (g_config.gameType) {
    case 0: return 0;
    case 1: return 1;
    case 2:
    case 4: return 3;
    default: return -1;
    }
}

static int b_on_player_select(void)
{
    u32 p;
    if (g_flow.step != 1 || (g_config.gameType != 0 && g_config.gameType != 2 && g_config.gameType != 4)) return 0;
    for (p = 0; p < 4; p++)
        if ((g_playerMasks.mask1 & (1u << p)) != 0u && g_playerSlots[p].flags5a[0] != 2 &&
            (g_menuPads[p].all.pressed & PAD_B) != 0u)
            return 1;
    return 0;
}

static int pausable(void)
{
    s8 step = g_flow.step;
    u8 part = g_session.unknown_01[0];
    if (step >= 1 && step <= 4) return 1;
    return step == 5 && (part == 1 || part == 2);
}

/* Makes the pause menu as fn_8c040560 does. Obj_Create links at the list's tail: the first object after the old tail
 * is the menu (9 parts), followed by what its set-up made. 0 if that does not hold (then no pause). */
static int make_menu(s32 v)
{
    GameObj *before = g_objListTail[PAUSE_LIST];
    GameObj *made;
    PauseMenu_Create(v);
    made = before ? before->next : g_objListHead[PAUSE_LIST];
    if (!made || made->partCount != 9 || made->index != -1 || made->subtype != v) {
        game_log_line("select quit: the pause menu was not where expected; no pause");
        return 0;
    }
    sq_menu = made;
    return 1;
}

static void select_pause(u32 addr, void *arg)
{
    (void)addr;
    (void)arg;
    s32 bit, v;
    sq_menu = NULL; /* a menu of ours outlives its pause only through Exit, whose mode change cleared the lists */
    if (g_flow.mode != GAME_MODE_BATTLE) return; /* the fight's own pause began */
    if (b_on_player_select()) {
        game_log_line("select quit: B on player select: to the main menu");
        Sound_StopAll();
        Game_ChangeMode(GAME_MODE_MENU);
        return;
    }
    v = variant();
    if (!pausable() || v < 0 || Pause_IsPadMissing() != 0u) return;
    bit = Pad_FindStartBit();
    if (((u32)g_playerMasks.inGame & (u32)bit) == 0u) return;
    if (g_flow.step < 5 && !make_menu(v)) return;
    game_log_line("select quit: START: pause at battle step %d (part %d)", g_flow.step, g_session.unknown_01[0]);
    Pause_Begin(0u, bit);
}

static void pause_end(u32 addr, void *arg)
{
    (void)addr;
    (void)arg;
    if (sq_menu) {
        GameObj *obj = sq_menu;
        sq_menu = NULL;
        while (obj) {
            GameObj *next = obj->next;
            Obj_Destroy(obj);
            obj = next;
        }
    }
}

#include "powerstone2_buttons.h"
#pragma data_seg()
#pragma bss_seg()

static int players_init(void)
{
    port_hook_call(0x8c101f98u, NULL, default_players, NULL);
    return 1;
}

static int pause_init(void)
{
    port_hook_call(0x8c05f450u, NULL, select_pause, NULL);
    port_hook_call(0x8c05f778u, NULL, pause_end, NULL);
    return 1;
}

static int buttons_init(void)
{
    port_pad_page_init(k_action_names, ACTIONS);
    port_hook_call(0x8c067928u, NULL, mapped, NULL);
    port_hook_call(0x8c058d94u, panel, NULL, NULL);
    return 1;
}

/* Older staged builds have neither moved tables nor the character wrappers.
 * Keep their existing selection controls usable until regenerated. */
#if PORT_EXTRA_RAM && PORT_PART_DRAW
#include "pvr.h"
int extra_option(const char *arg, const char *value);
int pvr_parts_blend_option(const char *value);
void Fighters8_HudFrame(void);
void Fighters8_Watch(void);
void Fighters8_SetOriginal(int original);
void ExtraFighters_SelectList(void);
int ExtraFighters_LoadData(void);

/* The story and arcade flows supply four fighter specs. Only Original
 * builds the expanded selection table. Set the count before the selection
 * screen is built (8c102574 and 8c101f98 loop to it) as well as on every
 * battle frame: a run that comes from Story or Arcade still has four. */
static void battle_slots(u32 addr, void *arg)
{
    (void)addr;
    (void)arg;
#if PORT_PS2_FIGHTER_DATA
    Fighters8_SetOriginal(g_config.gameType == 1);
#endif
}

static void extra_slots(u32 addr, void *arg)
{
    /* The moved CharSelect has eight entries. Its guest type describes four.
     * Controllers still use the four Maple ports, as in the original mod. */
    CharSlot *slots = &g_charSelect.slots[0];
    (void)addr;
    (void)arg;
    if (g_config.gameType != 1) return;
    for (s32 i = PLAYER_SLOTS; i < 8; ++i) {
        slots[i].unknown_00 = MSEL_KIND_CPU;
        slots[i].index = i;
        slots[i].unknown_08 = 0;
        slots[i].character = 0;
        slots[i].unknown_10 = 2;
    }
    game_log_line("player select: slots 5 to 8 CPU on Random");
}

static void fighter_hud(u32 addr, void *arg)
{
    (void)addr;
    (void)arg;
    Fighters8_Watch();
    Fighters8_HudFrame();
}

static int fighters_init(void)
{
    port_hook_call(0x8c102574u, battle_slots, NULL, NULL);
    port_hook_call(0x8c101f98u, battle_slots, extra_slots, NULL);
    port_hook_call(0x8c05f450u, battle_slots, fighter_hud, NULL);
    return 1;
}

static void kraken_select(u32 addr, void *arg)
{
    (void)addr;
    (void)arg;
    ExtraFighters_SelectList();
}

static int kraken_init(void)
{
#if PORT_PS2_FIGHTER_DATA
    if (!ExtraFighters_LoadData()) return 0;
#endif
    port_hook_call(0x8c101f98u, NULL, kraken_select, NULL);
    return 1;
}

static int artwork_init(void)
{
    const char *pack = host_arg("--texture-pack");
    if (!pack || !strcmp(pack, "on")) pvr_pack_option("--texture-pack", "HD-Faces");
    return 1;
}

static int parts_init(void)
{
    pvr_parts_blend_option("on");
    extra_option("--interp-scene", "only");
    if (!host_arg("--present")) extra_option("--present", "auto");
    return 1;
}

static int ps_features(void)
{
    static const PortAddon fighters = {
        "fighters8", "Eight fighters", "Add four CPU opponents and expand the HUD in Original mode",
        "Game", 1, 0, NULL, fighters_init, NULL, NULL
    };
    static const PortAddon kraken = {
        "kraken", "Kraken", "Add Kraken to character selection with his own moves, voice and HUD",
        "Game", 1, 0, NULL, kraken_init, NULL, NULL
    };
    static const PortAddon art = {
        "hd_faces", "HD faces and HUD", "Use high-resolution character portraits and clearer status panels",
        "Display", 1, 0, NULL, artwork_init, NULL, NULL
    };
    static const PortAddon parts = {
        "part_interpolation", "Per-object interpolation", "Match moving object parts between rendered frames",
        "Display", 1, 0, NULL, parts_init, NULL, NULL
    };
    /* The generator enables part tracking by default for part_draw games. */
    pvr_parts_blend_option("off");
    if (!port_addon_register(&fighters) || !port_addon_register(&kraken) ||
        !port_addon_register(&art) || !port_addon_register(&parts)) return 0;
    /* Legacy scripts remain usable. The registry still owns --addons off,
     * replay marks and any explicit --addon choices parsed afterwards. */
    const char *count = host_arg("--fighters"), *extra = host_arg("--kraken");
    if (count && (!strcmp(count, "4") || !strcmp(count, "8")))
        port_addons_option("--addon", *count == '8' ? "fighters8=on" : "fighters8=off");
    if (extra && (!strcmp(extra, "on") || !strcmp(extra, "off")))
        port_addons_option("--addon", !strcmp(extra, "on") ? "kraken=on" : "kraken=off");
    return 1;
}
#endif

static int ps_register(void)
{
    static const PortAddon players = {
        "player_defaults", "Automatic player slots", "Set disconnected slots to random CPU opponents",
        "Game", 1, 0, NULL, players_init, NULL, NULL
    };
    static const PortAddon pause = {
        "select_quit", "Pause during selection", "B returns to the menu while picking. Start pauses selection and introductions.",
        "Game", 1, 0, NULL, pause_init, NULL, NULL
    };
    static const PortAddon buttons = {
        "pad_screen", "Extra button assignments", "Press Y in Button Config to assign modern controller buttons",
        "Controls", 1, 0, NULL, buttons_init, NULL, NULL
    };
    if (!port_addon_register(&players) || !port_addon_register(&pause) || !port_addon_register(&buttons)) return 0;
#if PORT_EXTRA_RAM && PORT_PART_DRAW
    return ps_features();
#else
    return 1;
#endif
}
