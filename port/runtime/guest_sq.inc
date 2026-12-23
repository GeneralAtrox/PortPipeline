/* Store queue state and dispatch, included once by guest_mem.c. */
/* A store-queue send whose QACR names an area other than 3 (port/tools/tx_sqfast.py): area 4 goes to the TA's input
 * when the build has one (sdk/kamui_ta.c sets it), anything else is dropped, as the console's boot ROM and an unwired
 * area drop it; each area is logged once. a: the queue address; the 32 bytes the queue sent. */
static PortSqSink g_sq_ta;
int kamui_ta_autostart(void);
/* game.json sq_queue_only: SQ0 and SQ1 as the hardware holds them (byte a & 63 of a store at a in the window), filled by every
 * translated store into the window (tx/tc_rt_inline.h); a send away from RAM (port/tools/tx_sqfast.py) takes its queue's 32. */
u8 port_sq_hw[64];
static u32 g_sq_away_seen;

void port_sq_set_ta(PortSqSink sink) { g_sq_ta = sink; }

static int g_direct_active;
int port_sq_direct(int enabled)
{
    static void *staging;
    if (enabled && g_sq_ta && !staging)
        staging = VirtualAlloc((void *)(uintptr_t)TA_DIRECT_P2, TA_DIRECT_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_direct_active = enabled && g_sq_ta && staging;
    return g_direct_active;
}

void port_sq_away(u32 a, u32 qacr, const u32 *block)
{
    u32 area = (qacr >> 2) & 7u, phys = area << 26 | (a & 0x03ffffe0u);
    if (area == 4u && !g_sq_ta) kamui_ta_autostart(); /* a guest driving the TA itself (sdk/kamui_ta.c) */
    if (!(g_sq_away_seen & 1u << area)) {
        g_sq_away_seen |= 1u << area;
        port_log("store queues: first send to area %u (%08x, QACR %08x)%s\n", area, phys, qacr,
                 area == 4u && g_sq_ta ? ": the TA's input" : ": no RAM, dropped");
    }
    if (g_direct_active && phys - TA_DIRECT_PHYS < TA_DIRECT_BYTES)
        memcpy((void *)(uintptr_t)(phys | 0xa0000000u), block, 32);
    else if (area == 4u && g_sq_ta) g_sq_ta(phys, block);
}

/* A listed hardware register's store and the listed cache block ops: the port has no such hardware (its own code
 * does what the register drove), and its memory is coherent. */
void tc_hw_write32(u32 reg, u32 value)
{
    (void)reg;
    (void)value;
}

void tc_hw_write16(u32 reg, u16 value)
{
    (void)reg;
    (void)value;
}

void sh4_ocbi(u32 addr) { (void)addr; }

void sh4_ocbp(u32 addr) { (void)addr; }

void sh4_ocbwb(u32 addr) { (void)addr; }

/* pref @Rn where the translated function models no store queue (translate.py: the pointer came from its caller,
 * a drawer's vertices through an argument): a store-queue window address sends its queue as tx_sqfast.py's sq_pref
 * does, to the area QACR names (4: the TA, port_sq_away), else to its RAM block; any other address is a prefetch. */
void sh4_pref(u32 addr)
{
    u32 k = (addr >> 5) & 1u, qa, to = GUEST_RAM_BASE | (addr & 0x00ffffe0u), block[8];
    if (addr - GUEST_SQ_BASE >= 0x04000000u) return;
    qa = *(volatile u32 *)(uintptr_t)(GUEST_P4_QACR0 + k * 4u);
    /* With address translation enabled, Sonic Shuffle maps E00..E0F to
     * RAM and E10..E18 to the TA/YUV aperture using 1 MiB UTLB entries.
     * These mappings take priority over QACR, which still names RAM. */
    if ((*(volatile u32 *)(uintptr_t)0xff000010u & 1u) && utlb[0] && utlb[1]) {
        for (u32 i = 0; i < 64u; i++) {
            u32 tag = ((const u32 *)utlb[0])[i * 64u];
            if ((tag & 0xfff00100u) != ((addr & 0xfff00000u) | 0x100u)) continue;
            u32 data = ((const u32 *)utlb[1])[i * 64u];
            if ((data & 0x190u) != 0x190u) continue;
            u32 phys = (data & 0x1ff00000u) | (addr & 0xfffffu);
            qa = (phys >> 24) & 0x1cu;
            addr = GUEST_SQ_BASE | (phys & 0x03ffffffu);
            to = GUEST_RAM_BASE | (phys & 0x00ffffe0u);
            break;
        }
    }
#ifdef PORT_SQ_QUEUE_ONLY /* the window's stores are only in the hardware queue (tx/tc_rt_inline.h) */
    memcpy(block, port_sq_hw + k * 32u, sizeof block);
    if (((qa >> 2) & 7u) == 3u) memcpy((void *)(uintptr_t)to, block, sizeof block);
#else /* the window's stores landed in the RAM it mirrors */
    memcpy(block, (const void *)(uintptr_t)to, sizeof block);
#endif
    if (((qa >> 2) & 7u) != 3u) port_sq_away(addr, qa, block);
}
