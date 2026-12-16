/* VS uses seventeen draw layers. B7CC0 builds a projection per active pad
 * from a seven-word table, then calls the layer with the current pad index.
 * Global layers (bit zero) have just one pass and stay shared. */
static u32 pco_frame, pco_seat;

static int pco_remote(float *offset_x)
{
    (void)offset_x;
    u32 layer = rd32(pco_frame + 0x44);
    if (!layer || layer == 11 || layer >= 14 || (rd32(0x25ba18 + 4*layer) & 1)) return 0;
    return rd32(pco_frame + 0x48) != pco_seat;
}

/* VS loads different sprite atlases from story mode. Use the 1P anchors
 * for the durability/boost group and the four equipment displays while
 * keeping the VS sprite indices and their relative digit offsets. */
static void pco_widgets(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    u32 count = rd32(0x9cb1cc);
    if (!xbp_net_active() || count < 2 || count > 4) { orig(cpu); return; }
    u32 bars = count == 2 ? 0x204148 : 0x203f50;
    u32 right = count == 2 ? 0x205100 : 0x204d90;
    u32 pairs[] = {bars, bars + 28, bars + 56, bars + 84, 0x204a20, 0x204a48, right, right + 40};
    float saved[8][2], anchor[2];
    for (u32 i = 0; i < 8; ++i)
        memcpy(saved[i], xbp_ram(pairs[i] + 4, 8), 8);
    /* Move each gauge and its fill together. The VS artwork is smaller
     * than the story artwork, so their relative offsets differ. */
    for (u32 i = 0; i < 8; ++i) {
        u32 src = i < 4 ? 0x203d58 + 28*(i | 1) : (i < 6 ? 0x204340 : 0x2046b0) + (i & 1)*40;
        memcpy(anchor, xbp_ram(src + 4, 8), 8);
        if (i < 4 && !(i & 1)) {
            anchor[0] += saved[i][0] - saved[i+1][0];
            anchor[1] += saved[i][1] - saved[i+1][1];
        }
        memcpy(xbp_ram(pairs[i] + 4, 8), anchor, 8);
    }
    orig(cpu);
    for (u32 i = 0; i < 8; ++i)
        memcpy(xbp_ram(pairs[i] + 4, 8), saved[i], 8);
}

/* Reticle projection and scale are selected independently of the atlas. */
static void pco_hud(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    u32 vs = rd32(0x416998);
    if (!vs || !xbp_net_active()) { orig(cpu); return; }
    u32 count = rd32(vs + 0xee540);
    if (count > 1) wr32(vs + 0xee540, 1);
    orig(cpu);
    if (count > 1) wr32(vs + 0xee540, count);
}

static void pco_layout(XbCpu *cpu, u32 addr, void *ctx)
{
    (void)addr; (void)ctx;
    if (xbp_net_active() && rd32(0x9cb1cc) > 1) cpu->eax = rd32(0x25ba08);
}

static void pco_scene(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    u32 count = rd32(0x9cb1cc);
    if (!xbp_net_active() || count < 2 || count > 4) {
        orig(cpu);
        return;
    }
    /* B2940 compacts the two-player layout for nonconsecutive pads.
     * Supply its source records before compaction. Three and four use
     * the four fixed records directly. */
    u32 table = count == 2 ? 0x25b904 : 0x25b998;
    u32 saved[4][7], bytes = count == 2 ? 56 : 112;
    memcpy(saved, xbp_ram(table, bytes), bytes);
    for (u32 i = 0; i < bytes; i += 28)
        memcpy(xbp_ram(table + i, 28), xbp_ram(0x25b8e8, 28), 28);
    pco_frame = ((cpu->esp - 4) & ~15u) - 0xb0;
    pco_seat = (u32)xbp_net_seat();
    xbp_local.hide_draw = pco_remote;
    orig(cpu);
    xbp_local.hide_draw = NULL;
    memcpy(xbp_ram(table, bytes), saved, bytes);
}
