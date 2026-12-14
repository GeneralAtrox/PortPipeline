/* Register one boot transaction for all save-changing options. Bind the HDD
 * after the registry has resolved CLI/settings choices and before XBE code. */
enum { PC_GAME = 0x5043474d };
static char pc_arena_profile[65];
static int pc_load_slai;

static void pc_boot(void)
{
    char domain[384], digest[65];
    int custom = port_addon_enabled("pc_custom_chips");
    int slai = pc_load_slai;
    int supply = port_addon_enabled("pc_supply_boxes");
    int refunds = port_addon_enabled("pc_full_refunds");
    int money = port_addon_enabled("pc_money");
    int skip = port_addon_enabled("pc_skip_talk");
    if (slai) pc_install(&pc_slai);
    if (custom) pc_install(&pc_custom);
    if (pc_arena_profile[0] && !slai && !custom && !supply && !refunds && !money && !skip) {
        /* Retain the v1 training texture HDD exactly. */
        strcpy_s(digest, sizeof digest, pc_arena_profile);
    } else {
        int n = sprintf_s(domain, sizeof domain, "504C0001:v2:%s:%s:%s:%s:%d:%d:%d:%d",
                          MODULE_XBE, pc_arena_profile, slai ? pc_slai.sha : "-",
                          custom ? pc_custom.sha : "-", supply, refunds, money, skip);
        if (n <= 0 || !xbp_sha256(domain, (size_t)n, digest)) pc_fail("invalid profile");
    }
    if (!xbp_hdd_isolate(digest)) pc_fail("isolated HDD unavailable");
    if ((slai || custom) && !xbp_hook_add(PC_GAME, 0x1efdf, pc_shop, NULL, NULL, NULL))
        pc_fail("cannot bind BUY CHIP");
}

static int pc_enable(void)
{
    if (strcmp(xbp_disc_digest, MODULE_XBE)) return 0;
    if (xbp_addons_ready && xbp_addons_ready != pc_boot) return 0;
    xbp_addons_ready = pc_boot;
    return 1;
}

static int pc_content_start(void)
{
    if (!pc_enable()) return 0;
    pc_load_slai = pc_present(&pc_slai);
    if (arena_available()) return arena_start(pc_arena_profile);
    if (!pc_load_slai) pc_fail("S.L.A.I. pack disappeared");
    return pc_load_slai;
}

static const PortAddon pc_slai_content = {
    "pc_slai_content", "S.L.A.I. CHIP shops and arena textures",
    "48 CHIP families, seven city inventories and optional training packs", "Game",
    0, PORT_ADDON_SAVE_ISOLATED, pc_slai_available, pc_content_start, arena_stop, NULL
};
static const PortAddon pc_custom_chips = {
    "pc_custom_chips", "Ten custom CHIPs", "Rotate three cats and seven specialists in BUY CHIP", "Game",
    0, PORT_ADDON_SAVE_ISOLATED, pc_custom_available, pc_enable, NULL, NULL
};
