/* PAL profile layout and arena names from 7dd60, 7b920 and fc210..fc360.
 * Ask the guest to edit its profile. It owns the subsequent save, including
 * the checksum. A level override applies to the next Single Match only. */
enum { DR_CHEATS = 0x44524348, DR_LEVELS = 0x44524c56 };
static const char *const dr_cheats[] = {
    "Remove HUD (on or off)", "Unlock all arenas", "Unlock all teams and players", "Unlock everything"
};
static const char *const dr_levels[] = {
    "Use game selection",
    "Action>Sport", "Action>Sea Cats", "Action>Wasteland", "Action>Miners", "Action>Convicts",
    "Action>Extreme Sports", "Action>Space", "Action>Demons", "Action>Future Sport",
    "Action>Shaolin", "Action>Mystics", "Action>Mega Corp", "Action>Marines",
    "Action>First Blitzer", "Action>Bonus 1", "Action>Bonus 2", "Action>Bonus 3", "Action>Bonus 4",
    "Sports>Topdown 1", "Sports>Topdown 2", "Sports>Topdown 3", "Sports>Topdown 4",
    "Sports>Topdown 5", "Sports>Topdown 6", "Sports>Topdown 7", "Sports>Topdown 8",
    "Sports>Topdown 9", "Sports>Topdown 10", "Sports>Topdown 11", "Sports>Topdown 12",
    "Sports>Topdown 13", "Sports>Topdown 14",
    "User Profile", "Main menu", "Practice match (Tutorial)", "Single match", "Intro", "Title"
};
static const char *const dr_archives[] = {
    "", "sport", "seacats", "wasteland", "miners", "convicts", "extremesports",
    "space", "demons", "futuresport", "shaolin", "mystics", "megacorp", "marines",
    "firstblitzer", "bonus1", "bonus2", "bonus3", "bonus4",
    "topdown1", "topdown2", "topdown3", "topdown4", "topdown5", "topdown6", "topdown7",
    "topdown8", "topdown9", "topdown10", "topdown11", "topdown12", "topdown13", "topdown14"
};
_Static_assert(_countof(dr_levels) == _countof(dr_archives) + 6, "arena table");

static int dr_offline(void) { return !xbp_net_active() && port_addon_enabled("deathrow_tools"); }

static const PortMenuItem dr_commands[] = {
    {"Game", "&Cheats", PORT_MENU_SUBMENU, NULL, NULL, NULL, dr_cheats, NULL,
     _countof(dr_cheats), dr_offline, DR_CHEATS},
    {"Game", "&Level select", PORT_MENU_SUBMENU, NULL, NULL, NULL, dr_levels, NULL,
     _countof(dr_levels), dr_offline, DR_LEVELS}
};

static void dr_notice(const char *label)
{
    desktop.notice = label;
    desktop.until = xbp_frame_number() + 150;
    port_log("deathrow: %s\n", label);
}

/* Follow the actual front end. Never tear down a running match or skip
 * a save prompt. 42360 supplies the carousel, 42D10 owns navigation. */
static void dr_shortcut(HostPad *pad)
{
    u32 frame = xbp_frame_number(), page = desktop.menu_object;
    u32 choice = desktop.shortcut;
    /* Back saves the profile and enters the intro. Wait for the actual
     * movie (4/5) and splash (8) states before sending skip/start edges.
     * The splash ignores Start until its fade has finished. */
    if (choice > 6) {
        u32 boot = rd32(0x2a7b0c);
        if (frame > desktop.deadline || pad->buttons ||
            (desktop.page == 0x7dd6b && frame - desktop.page_at <= 2) ||
            (boot == 8 && choice == 16)) {
            desktop.shortcut = 0;
        } else if (frame >= desktop.next_edge && (boot == 4 || boot == 5 || boot == 8)) {
            pad->buttons |= HOST_PAD_START;
            desktop.next_edge = frame + 10;
        }
        return;
    }
    if (frame > desktop.deadline || frame - desktop.page_at > 2 || pad->buttons ||
        desktop.page != (choice == 2 ? 0x77eaeu : 0x4236bu) || !xbp_ram(page, 0x248)) {
        desktop.shortcut = 0;
        dr_notice(choice == 2 ? "Use from Choose View" : "Use from Main Menu");
        return;
    }
    if (frame < desktop.next_edge || rd32(page + 0x200)) return;
    if (choice == 1 || choice >= 5) {
        pad->buttons |= HOST_PAD_BACK;
        desktop.shortcut = choice == 5 ? 0 : choice + 10;
        desktop.next_edge = frame + 10;
        desktop.deadline = frame + 600;
        dr_notice(dr_levels[_countof(dr_archives) + choice - 1]);
        return;
    }
    if (choice == 2) pad->buttons |= HOST_PAD_B;
    else {
        u32 row = rd32(page + 0x244);
        if (row != choice - 3) {
            pad->buttons |= row > choice - 3 ? HOST_PAD_UP : HOST_PAD_DOWN;
            desktop.next_edge = frame + 24;
            return;
        }
        pad->buttons |= HOST_PAD_A;
    }
    dr_notice(dr_levels[_countof(dr_archives) + choice - 1]);
    desktop.shortcut = 0;
}

static void dr_pick(int tag, int index)
{
    if (!dr_offline()) return;
    if (tag == DR_LEVELS && (unsigned)index < _countof(dr_levels)) {
        if ((unsigned)index >= _countof(dr_archives)) {
            desktop.shortcut = (u32)index - (u32)_countof(dr_archives) + 1;
            desktop.next_edge = xbp_frame_number();
            desktop.deadline = desktop.next_edge + 180;
            return;
        }
        desktop.level = index;
        dr_notice(dr_levels[index]);
    }
    if (tag != DR_CHEATS || (unsigned)index >= _countof(dr_cheats)) return;
    if (index && !rd8(0x5634a0)) {
        dr_notice("Select a profile first");
        return;
    }
    if (index && !g_gfx.headless && !session_replaying() &&
        MessageBoxA(NULL, "Unlocks affect the current profile and can be saved permanently. Continue?",
                    dr_cheats[index], MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) != IDYES) return;
    if (index) desktop.cheats |= 1u << index;
    else desktop.cheats ^= 1u;
}

/* Before team assignment commits the settings and starts loading. The
 * game's string assignment (12f00) allocates enough space for the archive. */
static void dr_level(XbCpu *cpu, u32 address, void *ctx)
{
    (void)address;
    (void)ctx;
    if (xbp_net_active() || rd32(DR_MODE) != 3) return;
    int level = desktop.level;
    xbp_state_event(&level, sizeof level);
    if (!level || (unsigned)level >= _countof(dr_archives)) return;
    XbCpu call = *cpu;
    call.esp -= 32;
    u8 *text = xbp_ram(call.esp, 32);
    if (!text) return;
    memcpy(text, dr_archives[level], strlen(dr_archives[level]) + 1);
    call.eax = call.esp;
    call.ebx = 0x56540c;
    xbp_guest_call(&call, 0x12f00, 0, NULL);
    wr8(0x5658cc, (u8)(level > 18));
    port_log("deathrow: Single Match archive=%s sports=%u\n", dr_archives[level], rd8(0x5658cc));
    desktop.level = 0;
}

static void dr_apply(XbCpu *cpu, u32 cheats)
{
    static const u32 functions[] = {0, 0xfc2f0, 0xfc2b0, 0xfc210};
    if (cheats & 1) {
        wr32(0x5658f0, !rd32(0x5658f0));
        dr_notice(rd32(0x5658f0) ? "HUD hidden" : "HUD restored");
    }
    for (unsigned i = 1; i < _countof(functions); ++i) {
        if (!(cheats & (1u << i)) || !rd8(0x5634a0)) continue;
        XbCpu call = *cpu;
        call.edx = 0x5634a0;
        xbp_guest_call(&call, functions[i], 0, NULL);
        dr_notice(dr_cheats[i]);
        port_log("deathrow: profile locks arena=%u team=%u player=%u\n",
                 rd8(0x56366b), rd8(0x563656), rd8(0x56369c));
    }
}
