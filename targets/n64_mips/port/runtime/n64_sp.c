#include <string.h>
#include "n64_gbi.h"
void before_graphics(u32 data,u32 size);
int no_near,task_s2dex;
/* The task's data size is an upper bound: Ocarina of Time keeps S2DEX2's
 * data right after F3DZEX's. Read only up to the next microcode's
 * "RSP " identification string. */
static u32 ucode_window(const u8 *p,u32 size) {
    int seen=0;
    for (u32 i=0;i+4<=size;i++)
        if (!memcmp(p+i,"RSP ",4) && seen++) return i;
    return size;
}
/* Microcode built without near clipping (".NoN"), and F3DEX 1.21 as ares
 * runs it, draws geometry in front of the near plane with its depth clamped.
 * Banjo-Kazooie's sky dome sits entirely there. */
static int ucode_no_near(u32 addr,u32 size) {
    static const char f3dex121[]="F3DEX         1.21";
    const u8 *p=span(addr|0x80000000u,size);
    if (!p) return 0;
    size=ucode_window(p,size);
    for (u32 i=0;i+4<=size;i++) {
        if (!memcmp(p+i,".NoN",4)) return 1;
        if (i+sizeof f3dex121-1<=size && !memcmp(p+i,f3dex121,sizeof f3dex121-1)) return 1;
    }
    return 0;
}
/* Name string in a microcode's data segment, as gbi reads it on G_LOAD_UCODE. */
int ucode_s2dex(u32 addr,u32 size) {
    const u8 *p=span(addr|0x80000000u,size);
    if (!p) return 0;
    size=ucode_window(p,size);
    for (u32 i=0;i+5<=size;i++) if (!memcmp(p+i,"S2DEX",5)) return 1;
    return 0;
}
void sp_run(void) {
    const u8 *task=m.dmem+0xfc0;
    u32 kind=be32(task), data=be32(task+48), size=be32(task+52);
    if (kind==1) {
        static u32 ucode_seen=~0u;
        if (be32(task+24)!=ucode_seen) { ucode_seen=be32(task+24); no_near=ucode_no_near(ucode_seen,be32(task+28)); task_s2dex=ucode_s2dex(ucode_seen,be32(task+28)); }
        m.gfx++;
        before_graphics(data,size);
        gbi(data,size);
        /* A frozen RDP holds DP and the RSP's completion until the guest
         * unfreezes it: Rare's scheduler freezes it after each frame and
         * expects DP done only once the swap has been shown. */
        if (m.dp[3]&2) { m.dp[3]|=DP_CMD_BUSY; return; }
        m.mi[2]|=DP;
    } else if (kind==2) {
        m.audio++;
        audio_task(data,size);
    } else if (kind==4) jpeg_task(data,size);
    else fprintf(stderr,"unknown SP task %u at VI %u\n",kind,m.vi);
    sp_complete();
}
void rdp_done(void) {
    m.dp[3]&=~(u32)DP_CMD_BUSY;
    m.mi[2]|=DP;
    m.sp_due=m.clock+SP_AFTER_DP;
}
void sp_complete(void) {
    m.sp_due=0;
    m.sp[4]|=0x203;
    if (m.sp[4]&64) m.mi[2]|=SP;
}
