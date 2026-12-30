#include "w32_code.h"

static void flags(XbCpu *c,u32 v,u32 w)
{
    c->zf=!v; c->sf=v>>(w*8-1); c->pf=xb_par(v);
}

u32 w_alu(XbCpu *c,u32 op,u32 a,u32 b,u32 w)
{
    u32 m=mask(w),carry=(op==2 || op==3) ? c->cf : 0,r;
    a&=m; b&=m;
    c->cf=c->of=0;
    if (op==1) r=a|b;
    else if (op==4) r=a&b;
    else if (op==6) r=a^b;
    else {
        int sub=op==3 || op==5 || op==7;
        u64 wide=sub ? (u64)a-b-carry : (u64)a+b+carry;
        r=(u32)wide&m;
        c->cf=wide>m;
        c->of=((a^r)&(sub ? (a^b) : ~(a^b)))>>(w*8-1);
        c->af=((a^b^r)>>4)&1;
    }
    flags(c,r,w);
    return r;
}

u32 w_condition(XbCpu *c,u32 code)
{
    const u32 cc[]={c->of,c->cf,c->zf,c->cf|c->zf,c->sf,c->pf,c->sf^c->of,(c->sf^c->of)|c->zf};
    return cc[(code>>1)&7]^(code&1);
}

u32 w_shift(Decode *d,u32 op,u32 a,u32 n,u32 other)
{
    XbCpu *c=d->c;
    u32 m=mask(d->width),top=d->width*8-1,old=a>>top;
    n&=31;
    if (!n) return a;
    for (u32 i=0;i<n;++i) {
        u32 carry=c->cf;
        if (op==0 || op==2 || op==4 || op==8) {
            c->cf=a>>top;
            a=((a<<1)&m)|(op==0 ? c->cf : op==2 ? carry : op==8 ? other>>top : 0);
            other=(other<<1)&m;
        } else if (op==1 || op==3 || op==5 || op==7 || op==9) {
            c->cf=a&1;
            u32 bit=op==1 ? c->cf : op==3 ? carry : op==7 ? old : op==9 ? other&1 : 0;
            a=(a>>1)|(bit<<top);
            other>>=1;
        } else w_opcode(d);
    }
    if (n==1) c->of=(a>>top)^(op==1 || op==3 ? (a>>(top-1))&1 :
                               op==5 || op==7 || op==9 ? old : c->cf);
    if (op>=4) flags(c,a,d->width);
    return a;
}

u32 w_imul(XbCpu *c,u32 a,u32 b,u32 w)
{
    s64 p=(s64)sign(a,w)*sign(b,w);
    c->cf=c->of=p!=sign((u32)p,w);
    return (u32)p&mask(w);
}

void w_product(Decode *d,u32 op,u32 v)
{
    XbCpu *c=d->c;
    u32 w=d->width,m=mask(w),bits=w*8,lo=c->eax&m,hi=(w==1 ? c->eax>>8 : c->edx)&m;
    u64 pair=((u64)hi<<bits)|lo;
    if (op<6) {
        pair=op==4 ? (u64)lo*v : (u64)((s64)sign(lo,w)*sign(v,w));
        hi=(u32)(pair>>bits)&m; lo=(u32)pair&m;
        c->cf=c->of=op==4 ? hi!=0 : (s64)pair!=sign(lo,w);
    } else if (!v) w_fail("divide by zero",d->start);
    else if (op==6) {
        if (pair/v>m) w_fail("divide overflow",d->start);
        lo=(u32)(pair/v); hi=(u32)(pair%v);
    } else {
        s64 a=(s64)(pair<<(64-2*bits))>>(64-2*bits),b=sign(v,w);
        if ((a==INT64_MIN && b==-1) || a/b!=sign((u32)(a/b),w)) w_fail("idiv overflow",d->start);
        lo=(u32)(a/b)&m; hi=(u32)(a%b)&m;
    }
    if (w==1) c->eax=(c->eax&0xffff0000u)|(hi<<8)|lo;
    else { c->eax=(c->eax&~m)|lo; c->edx=(c->edx&~m)|hi; }
}
