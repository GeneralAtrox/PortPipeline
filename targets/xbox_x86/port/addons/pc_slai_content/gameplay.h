/* Guest offsets and cdecl return sites are pinned to Europe v4 by build.py. */
static int pc_bind(u32 fn, XbpPreFn pre, XbpPostFn post, XbpAroundFn around)
{
    return xbp_hook_add(PC_GAME, fn, pre, post, around, NULL);
}

static int pc_require(int bound)
{
    if (!bound) pc_fail("cannot bind gameplay hooks");
    return bound;
}

/* The two shop lists and their two settlement paths all multiply the price
 * by 0.5 after this call. Module 45 has a separate full-price path. */
static void pc_sell(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr;
    (void)ctx;
    u32 site = rd32(cpu->esp);
    u32 kind = rd32(cpu->esp + 4), id = rd32(cpu->esp + 8);
    orig(cpu);
    if (site != 0x21837 && site != 0x22538 && site != 0x22fa4 && site != 0x25505) return;
    if (kind == 5 && id == 45) return;
    if (cpu->eax <= 0x7fffffffu) cpu->eax *= 2;
}

static u32 pc_price(XbCpu *cpu, u32 kind, u32 id, u32 level)
{
    XbCpu saved = *cpu;
    u32 args[] = {kind, id, level};
    u32 value = xbp_guest_call(cpu, 0x932c7, 3, args);
    *cpu = saved;
    return value;
}

/* Returning toward zero refunds the difference. Crossing zero first
 * relinquishes the previous tune. The retail affordability test is unsigned,
 * while the wallet call in 31ae2 already accepts a signed delta. */
static void pc_tune(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr;
    (void)ctx;
    u32 site = rd32(cpu->esp), kind = rd32(cpu->esp + 4), id = rd32(cpu->esp + 8);
    u32 from = cpu->eax, to = rd32(cpu->esp + 12);
    orig(cpu);
    if (site != 0x2f445 && site != 0x31e28 && site != 0x31b9c) return;
    u32 before = pc_price(cpu, kind, id, from);
    u32 after = pc_price(cpu, kind, id, to);
    if (before <= after) cpu->eax = after - before;
    else if (site == 0x31e28) cpu->eax = 0;
    else if (site == 0x31b9c) cpu->eax = after - before;
    else cpu->eax = before - after;
}

static int pc_refund_start(void)
{
    return pc_enable() && pc_require(pc_bind(0x932c7, NULL, NULL, pc_sell) &&
                                     pc_bind(0x2f37e, NULL, NULL, pc_tune));
}

/* The drop function draws exactly three 15-bit rolls from the retail ring,
 * except when the rules prohibit money (and reroll). Use those same rolls.
 * Store the extra value in guest memory so a restore cannot reroll a box.
 * All downstream mesh, pickup effect and AI tables still see money kind 3. */
static u32 pc_rewards;

static u32 pc_tier(u32 roll)
{
    if (roll < 82) return 100000;  /* 0.25%, amounts in tens of NY */
    if (roll < 246) return 50000;  /* 0.50% */
    if (roll < 573) return 25000;  /* 1.00% */
    return 0;
}

static void pc_drop(XbCpu *cpu, u32 addr, void *ctx)
{
    (void)addr;
    (void)ctx;
    if (!(cpu->eax & 255u)) return;
    u32 last = rd32(0x416990);
    int allow_money = !rd8(rd32(PC_CONFIG) + 0x11074);
    for (u32 i = 0; i < 3; ++i) {
        u32 roll = rd32(0x201658 + 4 * ((last + 2045 + i) % 2047));
        u32 value = allow_money ? pc_tier(roll) : 0;
        wr32(pc_rewards + 4 * i, value);
        if (value) wr32(0x9668b8 + 40 * i, 3);
    }
}

static void pc_take(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr;
    (void)ctx;
    u32 box = rd32(cpu->esp + 4), slot = rd32(cpu->esp + 8);
    u32 reward = box < 3 ? rd32(pc_rewards + 4 * box) : 0;
    if (!reward || rd32(0x9668b8 + 40 * box) != 3) {
        orig(cpu);
        return;
    }
    u32 robot = rd32(rd32(0x416998) + 0xee554 + slot * 48);
    int active = rd8(robot + 0x40);
    orig(cpu);
    wr32(pc_rewards + 4 * box, 0);
    if (!active) return;
    wr32(robot + 24, rd32(robot + 24) + reward - 10000);
    port_log("pc_supply_boxes: slot %u collected %u NY\n", slot, reward * 10);
}

static int pc_supply_start(void)
{
    if (!pc_enable()) return 0;
    pc_rewards = xbp_alloc(12, 4096, 0x10000, XBP_KRES, 1);
    return pc_require(pc_rewards != 0xffffffffu && pc_bind(0x66b91, NULL, pc_drop, NULL) &&
                      pc_bind(0x66e50, NULL, NULL, pc_take));
}

static void pc_wallet(XbCpu *cpu, u32 addr, void *ctx)
{
    (void)cpu;
    (void)addr;
    (void)ctx;
    u32 money = rd32(PC_CONFIG) + 0x9d0;
    wr32(money, (rd32(money) & 0x80000000u) | 99999999u);
}

static int pc_money_start(void)
{
    return pc_enable() && pc_require(pc_bind(0xb1b56, pc_wallet, NULL, NULL));
}

static const PortAddon pc_full_refunds = {
    "pc_full_refunds", "Full resale value and tuning refunds",
    "Sell for list price and recover tuning value when moving toward zero", "Game",
    0, PORT_ADDON_SAVE_ISOLATED, NULL, pc_refund_start, NULL, NULL
};
static const PortAddon pc_supply_boxes = {
    "pc_supply_boxes", "High-value supply boxes",
    "Add 250,000, 500,000 and 1,000,000 NY to the carrier's money drops", "Game",
    0, PORT_ADDON_SAVE_ISOLATED, NULL, pc_supply_start, NULL, NULL
};
static const PortAddon pc_money = {
    "pc_money", "Cheat: maximum money", "Top up NY on the town status display", "Game",
    0, PORT_ADDON_SAVE_ISOLATED, NULL, pc_money_start, NULL, NULL
};
