#include "n64.h"

/* The half line the beam is on, counted from the last field boundary. */
static u32 vi_current(void) {
    u32 period=vi_period(), last=m.vi_reg[6]&0x3ff;
    u64 left=m.next_vi>m.clock?m.next_vi-m.clock:0;
    u64 into=left<period?period-left:0;
    return (u32)(into*(period==VI_PERIOD?525:last+1)/period);
}
u32 rcp_read(u32 a) {
    u32 i=(a>>2)&15;
    switch (a>>16) {
    case 0x404:
        if (i==7) { u32 old=m.sp[7]; m.sp[7]=1; return old; }
        return m.sp[i&7];
    case 0x410: return m.dp[i&7];
    case 0x430: return m.mi[i&3];
    case 0x440: return i==4?vi_current():m.vi_reg[i];
    case 0x450:
        if (i==3) return m.ai_next?0xc0000000:m.ai_due?0x40000000:0;
        if (i==1) return m.ai_due?(u32)((m.ai_due-m.clock)*4*48681812/((m.ai[4]+1ull)*46875000))&~7u:0;
        return m.ai[i&7];
    case 0x460: return m.pi[i];
    case 0x480: return i==6?((m.mi[2]&SI)?0x1000u:0u):m.si;
    case 0x800: return cart_storage==FLASH_BYTES?flash_status():0;
    default: return 0;
    }
}
static u32 pairs(u32 old,u32 v,u32 count) {
    for (u32 i=0;i<count;i++,v>>=2) {
        if (v&1) old&=~(1u<<i);
        if (v&2) old|=1u<<i;
    }
    return old;
}
void rcp_write(u32 a,u32 v) {
    u32 i=(a>>2)&15;
    switch (a>>16) {
    case 0x404:
        if (i==4) {
            u32 s=m.sp[4];
            if (v&1) s&=~1u;
            if (v&2) s|=1;
            if (v&4) s&=~2u;
            if (v&8) m.mi[2]&=~(u32)SP;
            if (v&16) m.mi[2]|=SP;
            m.sp[4]=(s&31)|(pairs(s>>5,v>>5,10)<<5);
            if (!(m.sp[4]&1)) sp_run();
        } else if (i==2 || i==3) {
            u32 n=((v&4095)|7)+1, addr=m.sp[0]&0x1ff8;
            u8 *p=span(m.sp[1]&0xfffff8,n);
            if (p && addr+n<=8192) {
                if (i==2) memcpy(m.dmem+addr,p,n);
                else memcpy(p,m.dmem+addr,n);
            }
        } else if (i<8) m.sp[i]=i==7?0:v;
        break;
    case 0x410:
        if (i==3) {
            m.dp[3]=pairs(m.dp[3],v,3);
            if ((m.dp[3]&(DP_CMD_BUSY|2))==DP_CMD_BUSY) rdp_done();
        }
        else m.dp[i&7]=v;
        break;
    case 0x430:
        if (i==3) m.mi[3]=pairs(m.mi[3],v,6);
        if (!i && (v&0x800)) m.mi[2]&=~(u32)DP;
        break;
    case 0x440:
        if (i==4) m.mi[2]&=~(u32)VI;
        else m.vi_reg[i]=v;
        break;
    case 0x450:
        if (i==3) m.mi[2]&=~(u32)AI;
        else if (i==1) ai_write(v&0x3fff8);
        else m.ai[i&7]=v;
        break;
    case 0x460:
        if (i==2 || i==3) pi_dma(v,i==2);
        else if (i==4) {
            if (v&2) m.mi[2]&=~(u32)PI;
            if (v&1) m.pi[4]=0;
        } else m.pi[i]=v;
        break;
    case 0x801:
        if (cart_storage==FLASH_BYTES && a==0x08010000) flash_command(v);
        break;
    case 0x480:
        if (!i) m.si=v;
        if (i==1 || i==4) si_dma(i==1);
        if (i==6) m.mi[2]&=~(u32)SI;
        break;
    }
}
