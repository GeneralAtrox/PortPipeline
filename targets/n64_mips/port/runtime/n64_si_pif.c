#include "save_trace.h"
#include "n64.h"

static u8 crc(const u8 *p) {
    unsigned v=0;
    for (int i=0;i<=32;i++)
        for (int j=7;j>=0;j--)
            v=(v<<1)^((v&128)?0x85u:0u)^(i==32?0u:(p[i]>>j)&1u);
    return (u8)v;
}
static int joy(u32 ch,u8 *p,u32 tx,u8 *r,u32 rx) {
    if (ch==4 && m.ee_size) {
        if ((*p==0 || *p==255) && rx>=3) {
            r[0]=r[2]=0;
            r[1]=m.ee_size==512?0x80:0xc0;
            return 1;
        }
        if (tx<2 || 8u*p[1]>=m.ee_size) return 0;
        u8 *block=m.eeprom+8*p[1];
        if (*p==4 && rx>=8) memcpy(r,block,8);
        else if (*p==5 && tx>=10 && rx) {
            SAVE_TRACE("n64", "write", "eeprom", 6, 0, 8u*p[1], 8, "\"guest_pc\":%u", m.cpu.pc);
            memcpy(block,p+2,8);
            m.dirty|=1;
            r[0]=0;
        } else return 0;
        return 1;
    }
    if (ch>=4 || !(m.connected&(1u<<ch))) return 0;
    if ((*p==0 || *p==255) && rx>=3) {
        r[0]=5; r[1]=0; r[2]=cart_pak?1:0;
    } else if (*p==1 && rx>=4) put32(r,m.pad[ch]);
    else if (tx>=3 && ((*p==2 && rx>=33) || (*p==3 && tx>=35 && rx))) {
        u32 a=be16(p+1)&0xffe0u;
        u8 *data=*p==2?r:p+3;
        if (m.rumble&(1u<<ch)) {
            if (*p==2) {
                u8 id=a>=0x8000 && a<0x9000 && m.pak_bank[ch]==0x80?0x80:0;
                memset(r,id,32);
            } else if (a==0x8000) m.pak_bank[ch]=data[0];
            else if (a==0xc000) m.motor=(m.motor&~(1u<<ch))|((u32)(data[0]&1)<<ch);
        } else if (a==0x8000) {
            /* The single-bank Controller Pak acknowledges bank probes but
             * never returns the Rumble Pak identification pattern. */
            if (*p==2) memset(r,0,32);
        } else if (a<32768) {
            SAVE_TRACE("n64", *p==2 ? "read" : "write", "mpk", 3, 0, ch*32768+a, 32,
                       "\"channel\":%u,\"guest_pc\":%u", ch, m.cpu.pc);
            if (*p==2) memcpy(r,m.pak[ch]+a,32);
            else { memcpy(m.pak[ch]+a,data,32); m.dirty|=2; }
        } else return 0;
        r[*p==2?32:0]=crc(data);
    } else return 0;
    return 1;
}
void si_dma(int receive) {
    u8 *p=span(m.si&0xfffff8,64);
    if (!p) return;
    if (!receive) memcpy(m.pif,p,64);
    if (receive || (m.pif[63]&1)) {
        u32 ch=0;
        for (u32 i=0;i<63 && ch<6;) {
            u32 tx=m.pif[i++];
            if (tx==254 || i>=63) break;
            if (tx==255) continue;
            if (!tx || tx==253) { ch++; continue; }
            u32 rx=m.pif[i]&63;
            if (i+1+tx+rx>63) break;
            u8 *cmd=m.pif+i+1;
            if (!receive || *cmd==1) m.pif[i]=(u8)(rx|(joy(ch,cmd,tx,cmd+tx,rx)?0:128));
            i+=1+tx+rx;
            ch++;
        }
        m.pif[63]=0;
        if (receive) memcpy(p,m.pif,64);
    }
    m.mi[2]|=SI;
    m.si_count++;
}
