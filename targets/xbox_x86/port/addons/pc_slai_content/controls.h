/* Answer only the talk VM's held-skip checks. The game still owns page
 * bookkeeping, event flags, unskippable dialogue and every choice. */
static void pc_talk(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr;
    (void)ctx;
    u32 site = rd32(cpu->esp);
    orig(cpu);
    switch (site) {
    case 0xc5d5a: case 0xc5df6: case 0xc5e2f:
    case 0xc60b5: case 0xc6a94: case 0xc6c34:
        cpu->eax = 1;
        break;
    }
}

static int pc_talk_start(void)
{
    return pc_enable() && pc_require(pc_bind(0xdf170, NULL, NULL, pc_talk));
}

static s8 pc_stick(float delta, s8 stick)
{
    if (!delta) return stick;
    float v = delta * 8.0f + (delta < 0 ? -32.0f : 32.0f);
    return (s8)(v < -127.0f ? -127.0f : v > 127.0f ? 127.0f : v);
}

static void pc_aim(s8 *rx, s8 *ry, u8 *lt, u8 *rt)
{
    PgNativeMouse mouse;
    u32 scene = rd32(0xcc9064);
    int fight = scene == 6 || scene == 10 || scene == 42;
    pg_native_mouse_mode(fight ? PG_MOUSE_LOOK : PG_MOUSE_LAYOUT);
    if (!fight || !pg_native_mouse(&mouse) || !mouse.captured) return;
    *rx = pc_stick(mouse.dx, *rx);
    *ry = pc_stick(mouse.dy, *ry);
    if ((mouse.buttons | mouse.pressed) & 1) *rt = 255;
    if ((mouse.buttons | mouse.pressed) & 2) *lt = 255;
}

static int pc_mouse_start(void)
{
    if (xbp_aim_hook || strcmp(xbp_disc_digest, MODULE_XBE)) return 0;
    xbp_aim_hook = pc_aim;
    return 1;
}

static void pc_mouse_stop(void)
{
    xbp_aim_hook = NULL;
    pg_native_mouse_mode(PG_MOUSE_LAYOUT);
}

static const PortAddon pc_skip_talk = {
    "pc_skip_talk", "Skip story conversations", "Hold the game's skip input on dialogue pages", "Game",
    0, PORT_ADDON_SAVE_ISOLATED, NULL, pc_talk_start, NULL, NULL
};
static const PortAddon pc_mouse_aim = {
    "pc_mouse_aim", "Combat mouse aim", "Turn with the mouse and fire with its buttons. Alt releases capture.", "Game",
    1, PORT_ADDON_LIVE, NULL, pc_mouse_start, pc_mouse_stop, NULL
};
