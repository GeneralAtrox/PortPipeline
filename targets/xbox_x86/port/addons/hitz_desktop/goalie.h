/* Lock goalie: no seat ever takes a goalie, so the CPU always plays goal. The game gives a seat a player in one
 * place (0x7cfb0), which also serves the puck pickup (0x6b970) and the shootout (0x7f2a0). Holding Switch asks
 * through 0x7de70 first. A press of Switch (0x7dbb0) already skips the goalie. Without a seat the goalie keeps the
 * game's own think and outlet pass, as with retail's per-side setting off.
 *
 * It is a registry add-on so that saved states and recordings carry it and online peers must match it: the seats are
 * game state, so both ends of a room have to refuse the same attaches. */
#define HITZ_LOCK 0x484c4f4bu
#define HITZ_LOCK_NAME "hitz_lock_goalie"
#define HITZ_ATTACH 0x7cfb0u    /* team.attach(player index, seat index); the callee pops 8 */
#define HITZ_TAKE_GOAL 0x7de70u /* team.takeGoalie(seat); the callee pops 4 and answers -1 to refuse */
#define HITZ_LESSON 0x188e0eu   /* Hockey School's scripted step that hands over the goalie returns here */
#define HITZ_GOALIE 3u          /* skater position at +0x34a0 */

static struct { int lesson; u32 told; } hitz_lock;

static void hitz_lock_say(const char *what)
{
    /* A held Switch asks again every frame: one line per hold. */
    u32 frame = xbp_frame_number();
    if (frame - hitz_lock.told > 30) port_log("hitz_lock_goalie: %s refused at %u\n", what, frame);
    hitz_lock.told = frame;
}

static void hitz_attach(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr, (void)ctx;
    u32 index = rd32(cpu->esp + 4), list = rd32(cpu->ecx);
    u32 player = index < 4 && xbp_ram(list, 16) ? rd32(list + 4 * index) : 0;
    if (!hitz_lock.lesson && player && xbp_ram(player, 0x34a4) && rd32(player + 0x34a0) == HITZ_GOALIE) {
        hitz_lock_say("goalie attach");
        cpu->esp += 12; /* ret 8: the seat stays where it is */
        return;
    }
    orig(cpu);
}

static void hitz_take_goal(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr, (void)ctx;
    if (rd32(cpu->esp) == HITZ_LESSON) { /* the lesson is about playing goal and waits for it */
        hitz_lock.lesson = 1;
        orig(cpu);
        hitz_lock.lesson = 0;
        return;
    }
    hitz_lock_say("held Switch");
    cpu->eax = 0xffffffffu; /* the game's own answer when the goalie cannot be taken */
    cpu->esp += 8;          /* ret 4 */
}

static int hitz_lock_start(void)
{
    hitz_lock.lesson = 0;
    hitz_lock.told = 0;
    if (strcmp(xbp_disc_digest, MODULE_XBE)) return 0;
    if (xbp_hook_add(HITZ_LOCK, HITZ_ATTACH, NULL, NULL, hitz_attach, NULL) &&
        xbp_hook_add(HITZ_LOCK, HITZ_TAKE_GOAL, NULL, NULL, hitz_take_goal, NULL))
        return 1;
    xbp_hook_remove(HITZ_LOCK);
    return 0;
}

static void hitz_lock_stop(void) { xbp_hook_remove(HITZ_LOCK); }

/* PORT_ADDON_NETPLAY without net operations only makes the default (off) count: peers match it like any add-on. */
static const PortAddon hitz_lock_goalie = {
    HITZ_LOCK_NAME, "Lock goalie", "Never take control of your goalie; the computer plays goal", "Game",
    0, PORT_ADDON_LIVE | PORT_ADDON_NETPLAY, NULL, hitz_lock_start, hitz_lock_stop, NULL
};
