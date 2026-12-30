/* x87 instructions of the checked fallback (w32_code.c).
 * Nearest existing: x86core/decode_x87.py - the same opcode map at build
 * time. Both call the shared exact arithmetic of xb_x87.h. */
#include "w32_code.h"

static const u32 arith[]={XB_FADD,XB_FMUL,0,0,XB_FSUB,XB_FSUBR,XB_FDIV,XB_FDIVR};

static void put64(u32 p,u64 v) { wr32(p,(u32)v); wr32(p+4,(u32)(v>>32)); }

static void numeric(XbCpu *c,u32 op,u32 k,u32 p)
{
    int compare=k==2 || k==3;
    if (op==0xd8) { if (compare) xb_fcom_m32(c,rd32(p)); else xb_fop_m32(c,arith[k],rd32(p)); }
    else if (op==0xdc) { if (compare) xb_fcom_m64(c,XB_RD64(p)); else xb_fop_m64(c,arith[k],XB_RD64(p)); }
    else {
        s32 v=op==0xda ? (s32)rd32(p) : (s16)rd16(p);
        if (compare) xb_fcom_int(c,v); else xb_fop_int(c,arith[k],v);
    }
    if (k==3) xb_fpop(c);
}

static void memory(Decode *d,u32 op,u32 k,u32 p)
{
    XbCpu *c=d->c;
    u32 bits=op==0xdd ? 64u : op==0xdf ? 16u : 32u;
    if (!(op&1)) { numeric(c,op,k,p); return; }
    if (k==1 && op!=0xd9) { xb_fisttp(c,p,bits); return; }
    if (k==2 || k==3) {
        if (op==0xd9) wr32(p,xb_fst32(c));
        else if (op==0xdd) put64(p,xb_fst64(c));
        else if (op==0xdb) wr32(p,(u32)xb_fist(c,32));
        else wr16(p,(u32)xb_fist(c,16)&65535);
        if (k==3) xb_fpop(c);
        return;
    }
    switch (op<<4|k) {
    case 0xd90: xb_fld32(c,rd32(p)); return;
    case 0xdb0: xb_fild(c,(s32)rd32(p)); return;
    case 0xdd0: xb_fld64(c,XB_RD64(p)); return;
    case 0xdf0: xb_fild(c,(s16)rd16(p)); return;
    case 0xd94: if (d->width==4) { xb_fldenv(c,p); return; } break;
    case 0xd95: xb_fldcw(c,rd16(p)); return;
    case 0xd96: if (d->width==4) { xb_fnstenv(c,p); return; } break;
    case 0xd97: wr16(p,c->fcw); return;
    case 0xdb5: { u64 v=XB_RD64(p); xb_fld80(c,v,rd16(p+8)); return; }
    case 0xdb7: { XbF80 v=xb_fst80(c); put64(p,v.sig); wr16(p+8,v.se); xb_fpop(c); return; }
    case 0xdd4: xb_frstor(c,p,8*d->width); return;
    case 0xdd6: xb_fnsave(c,p,8*d->width); return;
    case 0xdd7: wr16(p,xb_fnstsw(c)); return;
    case 0xdf5: xb_fild(c,(s64)XB_RD64(p)); return;
    case 0xdf7: put64(p,xb_fist(c,64)); xb_fpop(c); return;
    default: break;
    }
    w_opcode(d);
}

static void constant(Decode *d,u32 mod)
{
    XbCpu *c=d->c;
    switch (mod) {
    case 0xd0: xb_fwait(c); return;
    case 0xe0: xb_fchs(c); return;
    case 0xe1: xb_fabs(c); return;
    case 0xe4: xb_ftst(c); return;
    case 0xe5: xb_fxam(c); return;
    case 0xf4: xb_fxtract(c); return;
    case 0xf5: xb_fprem1(c); return;
    case 0xf8: xb_fprem(c); return;
    case 0xfa: xb_fsqrt(c); return;
    case 0xfc: xb_frndint(c); return;
    case 0xfd: xb_fscale(c); return;
    case 0xf0: case 0xf1: case 0xf2: case 0xf3: case 0xf9: case 0xfb: case 0xfe: case 0xff:
        xb_ftrans(c,mod); return;
    default: break;
    }
    if (mod<0xe8 || mod>0xee) w_opcode(d);
    xb_fldc(c,mod-0xe8);
}

static void compare(XbCpu *c,u32 i,u32 quiet,int pop)
{
    u32 r=xb_fcomi(c,i,quiet);
    c->zf=(r>>6)&1; c->pf=(r>>2)&1; c->cf=r&1;
    c->of=c->sf=c->af=0;
    if (pop) xb_fpop(c);
}

/* FCMOVcc: B, E, BE and P, then their inverses. */
static void move(XbCpu *c,u32 op,u32 k,u32 i)
{
    static const u32 codes[]={0x82,0x84,0x86,0x8a};
    xb_fxch(c,i);
    if (w_condition(c,codes[k]+(op&1))) xb_fstst(c,i);
    else xb_fxch(c,i);
}

static void stack(Decode *d,u32 op,u32 mod)
{
    XbCpu *c=d->c;
    u32 k=(mod>>3)&7,i=mod&7;
    if (op==0xd8) {
        if (k==2 || k==3) { xb_fcom_st(c,i,0); if (k==3) xb_fpop(c); }
        else xb_fop_st(c,arith[k],0,i);
    } else if (op==0xd9 && !k) xb_fldst(c,i);
    else if (op==0xd9 && k==1) xb_fxch(c,i);
    else if (op==0xd9) constant(d,mod);
    else if ((op==0xda && mod==0xe9) || (op==0xde && mod==0xd9)) {
        xb_fcom_st(c,1,op==0xda); xb_fpop(c); xb_fpop(c);
    } else if ((op==0xda || op==0xdb) && k<4) move(c,op,k,i);
    else if (op==0xdb && mod==0xe2) xb_fnclex(c);
    else if (op==0xdb && mod==0xe3) xb_fninit(c);
    else if ((op==0xdb || op==0xdf) && (k==5 || k==6)) compare(c,i,k==5,op==0xdf);
    else if ((op==0xdc || op==0xde) && k!=2 && k!=3) {
        /* The destination is ST(i), which swaps each reversed pair. */
        xb_fop_st(c,arith[k>3 ? k^1 : k],i,0);
        if (op==0xde) xb_fpop(c);
    } else if (op==0xdd && !k) xb_ffree(c,i);
    else if (op==0xdd && (k==2 || k==3)) { xb_fstst(c,i); if (k==3) xb_fpop(c); }
    else if (op==0xdd && (k==4 || k==5)) { xb_fcom_st(c,i,1); if (k==5) xb_fpop(c); }
    else if (op==0xdf && mod==0xe0) c->eax=(c->eax&0xffff0000u)|xb_fnstsw(c);
    else w_opcode(d);
}

void w_x87(Decode *d,u32 op,u32 mod,u32 addr)
{
    if (mod<0xc0) memory(d,op,(mod>>3)&7,addr);
    else stack(d,op,mod);
}
