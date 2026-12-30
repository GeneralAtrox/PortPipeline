/* Legacy floating-point state in long mode. The shared x87 stack is physical,
   while the FXSAVE payload is in logical ST order. FTW stays physical. */
#ifndef X64_STATE_H
#define X64_STATE_H

static inline int xfxstate(X64Cpu *c, u64 addr, int restore, int wide)
{
    if (addr & 15) return 0;
    u8 *p = c->map(c,addr,512,!restore);
    XbCpu *f = &c->fp;
    const u32 mask = 0xffff;
    if (restore) {
        u32 mxcsr;
        u16 cw, sw, op;
        memcpy(&mxcsr,p+24,4);
        if (mxcsr & ~mask) return 0;
        memcpy(&cw,p,2);
        memcpy(&sw,p+2,2);
        memcpy(&op,p+6,2);
        f->fcw = XB_FCW(cw);
        f->fsw = sw & ~0x3800u;
        f->ftop = (sw >> 11) & 7;
        f->fempty = 255u ^ p[4];
        f->mxcsr = mxcsr;
        c->fop = op & 0x7ffu;
        c->fip = c->fdp = 0;
        memcpy(&c->fip,p+8,wide ? 8 : 4);
        memcpy(&c->fdp,p+16,wide ? 8 : 4);
    } else {
        u16 sw = (u16)xb_fnstsw(f);
        memcpy(p,&f->fcw,2);
        memcpy(p+2,&sw,2);
        p[4] = (u8)~f->fempty;
        p[5] = 0;
        memcpy(p+6,&c->fop,2);
        memset(p+8,0,16); /* flat selectors */
        memcpy(p+8,&c->fip,wide ? 8 : 4);
        memcpy(p+16,&c->fdp,wide ? 8 : 4);
        memcpy(p+24,&f->mxcsr,4);
        memcpy(p+28,&mask,4);
    }
    for (u32 j=0; j<8; ++j) {
        XbF80 *st = &f->st[(f->ftop+j)&7];
        u8 *slot = p+32+16*j;
        if (restore) {
            memcpy(&st->sig,slot,8);
            st->se = 0;
            memcpy(&st->se,slot+8,2);
        } else {
            memcpy(slot,&st->sig,8);
            memcpy(slot+8,&st->se,2);
        }
    }
    for (u32 j=0; j<16; ++j) {
        u8 *slot = p+160+16*j;
        if (restore) memcpy(&c->ymm[j].xmm,slot,16);
        else memcpy(slot,&c->ymm[j].xmm,16);
    }
    return 1;
}

static inline void xfbld(X64Cpu *c, u64 addr)
{
    const u8 *p = c->map(c,addr,10,0);
    s64 value = 0;
    for (int j=8; j>=0; --j)
        value = value*100 + 10*(p[j]>>4) + (p[j]&15);
    xb_fild(&c->fp,value);
    if (p[9]&128) xb_fchs(&c->fp); /* preserve negative zero */
}

static inline void xfbstp(X64Cpu *c, u64 addr)
{
    u8 *p = c->map(c,addr,10,1);
    XbCpu *f = &c->fp;
    u32 old = f->fsw;
    u8 sign = (u8)((f->st[f->ftop].se >> 8)&128);
    u64 bits = xb_fist(f,64);
    u64 magnitude = sign ? 0ull-bits : bits;
    if (magnitude >= 1000000000000000000ull) {
        /* Invalid conversion supersedes the rounding exception. */
        f->fsw = (old & ~XF_C1) | XF_IE;
        memset(p,0,7);
        p[7]=0xc0;
        p[8]=p[9]=0xff;
    } else {
        for (int j=0; j<9; ++j) {
            p[j]=(u8)((magnitude%10) | (((magnitude/10)%10)<<4));
            magnitude/=100;
        }
        p[9]=sign;
    }
    xb_fpop(f);
}
#endif
