#include "n64.h"
void before_graphics(u32 data,u32 size);
void sp_run(void) {
    const u8 *task=m.dmem+0xfc0;
    u32 kind=be32(task), data=be32(task+48), size=be32(task+52);
    if (kind==1) {
        m.gfx++;
        before_graphics(data,size);
        gbi(data,size);
        m.mi[2]|=DP;
    } else if (kind==2) {
        m.audio++;
        audio_task(data,size);
    } else fprintf(stderr,"unknown SP task %u at VI %u\n",kind,m.vi);
    m.sp[4]|=0x203;
    if (m.sp[4]&64) m.mi[2]|=SP;
}
