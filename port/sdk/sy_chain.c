/* Platform layer: Shinobi's interrupt chain (syChainAddHandler, syChainDeleteHandler).
 *
 * A game hangs handlers on interrupt events; Shinobi calls each event's handlers in priority order, the lowest number
 * first. The port raises the vertical blank (0x900), Maple DMA end (0xa00, the peripheral and backup servers),
 * GD-ROM DMA end (0xa40), after each DMA read or stream piece the boot ROM's drive moves (bios_gd.c port_gd_dma_irq;
 * Shinobi's GDFS hangs its transfer-end call there), and the G2 DMA ends (0xa60 + 0x20 n for
 * channel n), at the vertical blank after holly_g2.c moved the channel's data (Soul Calibur's GDFS reads into sound RAM
 * through channel 0 and waits for the channel's end call). The others (0x920 horizontal blank, 0xb00
 * the external / GD-ROM line) need hardware the port has none of: their handlers are kept and
 * never run, and each one goes to the log.
 *
 * A handler is a host function (readable C) or the guest address of the game's own (translator C: Soul Calibur's
 * vertical blank counters); either is called at its address, a guest one through its dispatch thunk as Kamui's
 * handler is (kamui_hw.c), with the translated code's registers kept round it. The module brings its own plain types
 * (a u32 handle, a u32 handler), so a registry with Shinobi's SYCHAIN and SyChainFunc or the library matcher's plain
 * prototype links to it alike; a game turns it on in game.json "sdk".
 *
 * Needs from the game's headers: the two function names. */
#include "platform.h"
#include "port.h"
#include "sh4_context.h"

#define EV_VBLANK 0x900
#define EV_MAPLE_DMA 0xa00
#define EV_GD_DMA 0xa40
#define EV_G2_DMA 0xa60 /* channel n: 0xa60 + 0x20 n */
#define G2_CHANNELS 4u
#define HANDLERS 16u

typedef void (*SyChainCall)(void *arg);

static struct {
    s32 event;
    u32 fn;
    u32 priority;
    void *arg;
    u32 seq; /* registration order: equal priorities run first come, first served */
} g_chain[HANDLERS];
static u32 g_seq;
static int g_vblank_task, g_gd_hooked;
static int g_maple_hooked, g_maple_started;
static u32 g_maple_handlers;

/* One event: every live handler of it, by priority then registration order. */
static void raise_event(s32 event)
{
    u32 done = 0;
    for (;;) {
        u32 best = HANDLERS;
        for (u32 i = 0; i < HANDLERS; i++) {
            if (!g_chain[i].fn || g_chain[i].event != event || (done >> i & 1u)) continue;
            if (best == HANDLERS || g_chain[i].priority < g_chain[best].priority ||
                (g_chain[i].priority == g_chain[best].priority && g_chain[i].seq < g_chain[best].seq))
                best = i;
        }
        if (best == HANDLERS) return;
        done |= 1u << best;
        Sh4Context context;
        sh4_context_save(&context);
        ((SyChainCall)(uintptr_t)guest_fold(g_chain[best].fn))(g_chain[best].arg);
        sh4_context_load(&context);
    }
}

/* A translated driver starts a Maple transfer by setting MDST. The register-level bus
 * completes it before the next guest call or at the next blank. Observe the send on
 * return from the driver, before that poll clears MDST. Hardware-triggered DMA runs
 * once per blank while enabled. Only the native chain needs this notification. */
#define SB_MDST (0x6c18u / 4u)
#define SB_MDEN (0x6c14u / 4u)
#define SB_MDTSEL (0x6c10u / 4u)
#define SB_ISTNRM (0x6900u / 4u)
#define MAPLE_END (1u << 12)

static void maple_start(u32 target, void *arg)
{
    (void)target;
    (void)arg;
    if (!g_maple_handlers || g_maple_started) return;
    volatile u32 *r = guest_hw_regs();
    if (r && (r[SB_MDST] & r[SB_MDEN] & 1u)) g_maple_started = 1;
}

static void maple_end(void)
{
    volatile u32 *r = guest_hw_regs();
    if (!r || !(r[SB_MDEN] & 1u)) {
        g_maple_started = 0;
        return;
    }
    if ((r[SB_MDST] & 1u) || (!g_maple_started && !(r[SB_MDTSEL] & 1u))) return;
    g_maple_started = 0;
    /* The handler acknowledges its bit by writing it back. Preserve other pending sources. */
    u32 status = r[SB_ISTNRM];
    r[SB_ISTNRM] = MAPLE_END;
    raise_event(EV_MAPLE_DMA);
    r[SB_ISTNRM] = status & ~MAPLE_END;
}

static void vblank_chain(void *unused)
{
    u32 g2 = holly_g2_take_done();
    (void)unused;
    for (u32 n = 0; n < G2_CHANNELS; n++)
        if (g2 >> n & 1u) raise_event((s32)(EV_G2_DMA + 0x20u * n));
    if (g_maple_handlers) maple_end();
    raise_event(EV_VBLANK);
}

static void gd_dma_chain(void *unused)
{
    (void)unused;
    raise_event(EV_GD_DMA);
}

/* The handle is the slot + 1 (0 means the chain is full, as Shinobi's NULL). */
u32 syChainAddHandler(s32 event, u32 func, u32 priority, void *arg)
{
    for (u32 i = 0; i < HANDLERS; i++) {
        if (g_chain[i].fn) continue;
        g_chain[i].event = event;
        g_chain[i].fn = func;
        g_chain[i].priority = priority;
        g_chain[i].arg = arg;
        g_chain[i].seq = g_seq++;
        if ((event == EV_VBLANK || event == EV_MAPLE_DMA || (u32)(event - EV_G2_DMA) < 0x20u * G2_CHANNELS) && !g_vblank_task) {
            port_add_vblank_task(vblank_chain, NULL);
            g_vblank_task = 1;
        } else if (event == EV_GD_DMA) {
            if (!g_gd_hooked) port_gd_dma_irq(gd_dma_chain, NULL);
            g_gd_hooked = 1;
            port_log("sy_chain: event a40 handler %08x raised after each GD-ROM DMA transfer\n", func);
        }
        if (event == EV_MAPLE_DMA) {
            if (!g_maple_hooked) port_hook_call(0u, NULL, maple_start, NULL);
            g_maple_hooked = 1;
            g_maple_handlers |= 1u << i;
            port_log("sy_chain: event a00 handler %08x raised after Maple DMA\n", func);
        } else if ((u32)(event - EV_G2_DMA) < 0x20u * G2_CHANNELS && !((u32)(event - EV_G2_DMA) & 0x1fu)) {
            port_log("sy_chain: event %03x handler %08x raised after each G2 DMA of its channel\n", (u32)event, func);
        } else if (event != EV_VBLANK && event != EV_GD_DMA) {
            port_log("sy_chain: event %03x handler %08x kept, the port never raises it\n", (u32)event, func);
        }
        return i + 1u;
    }
    port_log("sy_chain: full, event %03x handler dropped\n", (u32)event);
    return 0;
}

void syChainDeleteHandler(u32 handle)
{
    if (handle < 1u || handle > HANDLERS) return;
    g_chain[handle - 1u].fn = 0;
    g_maple_handlers &= ~(1u << (handle - 1u));
    if (!g_maple_handlers) g_maple_started = 0;
}
