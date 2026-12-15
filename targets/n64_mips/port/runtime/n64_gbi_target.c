#include "n64_gbi.h"
#include "n64_gbi_state.h"

/* Color images that are not a screen (Pokemon Stadium composes menu panels
 * and model portraits this way) are textures the same list samples later. The
 * GPU target never reaches RDRAM, so those primitives are rasterized into
 * guest memory with the scalar path. The pass is part of guest state: it also
 * runs on silent and unrendered ticks.
 *
 * A screen is as wide as the VI image, or one of the two standard widths, so a
 * frame drawn just before a resolution change still reaches the display. */
static struct { u32 addr,width,size,first; float wide,tall; } pass;

static int offscreen(u32 addr,u32 width,u32 size) {
    u32 vi=m.vi_reg[2]&4095;
    return vi && size && addr!=g.depth && width!=320 && width!=640 &&
           width!=vi && width*2!=vi;
}
void target_flush(void) {
    if (!g.offscreen) return;
    if (frame.count>pass.first && pass.addr!=g.depth)
        target_write(pass.first,pass.addr,pass.width,pass.size,(u32)g.raw.bottom);
    frame.count=pass.first;
    wide=pass.wide; tall=pass.tall;
    g.offscreen=0;
}
/* G_SETCIMG. Returns nonzero when the new image is offscreen. */
int target_set(u32 addr,u32 width,u32 size) {
    int was=g.offscreen;
    target_flush();
    if (offscreen(addr,width,size)) {
        pass.addr=addr; pass.width=width; pass.size=size; pass.first=frame.count;
        pass.wide=wide; pass.tall=tall;
        wide=tall=1;
        g.offscreen=1;
        g.pixel=g.py=1;
        g.clip=g.raw;
        return 1;
    }
    if (was) g.clip=gbi_scissor(g.raw.left*g.pixel,g.raw.top*g.py,g.raw.right*g.pixel,g.raw.bottom*g.py);
    return 0;
}
