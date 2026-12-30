/* Checked IA-32 fallback. No executable host mapping or cached operands. */
#include "w32_code.h"

void w_opcode(Decode *d)
{
    fprintf(stderr,"unsupported opcode bytes=");
    for (u32 i=0;i<15 && w_code_page(d->start+i);++i) fprintf(stderr,"%02x",rd8(d->start+i));
    fputc('\n',stderr);
    w_fail("x86 opcode",d->start);
}

static u32 fetch(Decode *d,u32 n)
{
    u32 p=d->pc;
    if (p+n-d->start>15 || !w_code_page(p) || !w_code_page(p+n-1)) w_fail("instruction fetch",p);
    d->pc+=n;
    return n==1 ? rd8(p) : n==2 ? rd16(p) : rd32(p);
}

static u32 *reg(XbCpu *c,u32 r)
{
    u32 *regs[]={&c->eax,&c->ecx,&c->edx,&c->ebx,&c->esp,&c->ebp,&c->esi,&c->edi};
    return regs[r&7];
}

static Operand direct(u32 r) { Operand a={r&7,1}; return a; }
static Operand memory(u32 addr) { Operand a={addr,0}; return a; }

static u32 get(XbCpu *c,Operand a,u32 w)
{
    if (!a.reg) return w==1 ? rd8(a.addr) : w==2 ? rd16(a.addr) : rd32(a.addr);
    if (w==1 && a.addr>=4) return (*reg(c,a.addr-4)>>8)&255;
    return *reg(c,a.addr)&mask(w);
}

static void put(XbCpu *c,Operand a,u32 w,u32 v)
{
    if (!a.reg) {
        if (w==1) wr8(a.addr,v);
        else if (w==2) wr16(a.addr,v);
        else wr32(a.addr,v);
    } else {
        u32 shift=w==1 && a.addr>=4 ? 8u : 0u;
        u32 *p=reg(c,shift ? a.addr-4 : a.addr);
        *p=(*p&~(mask(w)<<shift))|((v&mask(w))<<shift);
    }
}

static Operand operand(Decode *d,u32 mod,int lea)
{
    u32 r=mod&7,mode=mod>>6,addr=0;
    if (mode==3) return direct(r);
    if (r==4) {
        u32 sib=fetch(d,1),index=(sib>>3)&7;
        r=sib&7;
        if (index!=4) addr=*reg(d->c,index)<<(sib>>6);
    }
    int disp=!mode && r==5;
    addr+=disp ? fetch(d,4) : *reg(d->c,r);
    if (mode==1) addr+=(u32)(s8)fetch(d,1);
    if (mode==2) addr+=fetch(d,4);
    if (!lea) {
        u32 seg=d->segment==6 ? (!disp && (r==4 || r==5) ? 2u : 3u) : d->segment;
        if (d->c->seg_null&(1u<<seg)) w_fail("null selector",d->start);
        if (seg==4) addr+=d->c->fs_base;
    }
    return memory(addr);
}

static void push(XbCpu *c,u32 w,u32 v)
{
    c->esp-=w;
    put(c,memory(c->esp),w,v);
}

static u32 pop(XbCpu *c,u32 w)
{
    u32 v=get(c,memory(c->esp),w);
    c->esp+=w;
    return v;
}

static void strings(Decode *d,u32 op)
{
    XbCpu *c=d->c;
    u32 w=d->width,delta=c->df ? 0-w : w;
    u32 seg=d->segment==6 ? 3 : d->segment;
    while (!d->rep || c->ecx) {
        Operand src=memory(c->esi+(seg==4 ? c->fs_base : 0)),dst=memory(c->edi);
        int source=op==0xa4 || op==0xa6 || op==0xac;
        if ((source && (c->seg_null&(1u<<seg))) || (op!=0xac && (c->seg_null&1)))
            w_fail("string selector",d->start);
        if (op==0xa4) put(c,dst,w,get(c,src,w));
        else if (op==0xaa) put(c,dst,w,c->eax);
        else if (op==0xac) put(c,direct(0),w,get(c,src,w));
        else w_alu(c,7,op==0xa6 ? get(c,src,w) : c->eax,get(c,dst,w),w);
        if (source) c->esi+=delta;
        if (op!=0xac) c->edi+=delta;
        if (!d->rep) break;
        --c->ecx;
        if ((op==0xa6 || op==0xae) && c->zf!=(u32)(d->rep==0xf3)) break;
        if (!(c->ecx&1023)) xb_tick(c,c->esp);
    }
}

static void incdec(XbCpu *c,Operand a,u32 w,u32 dec)
{
    u32 cf=c->cf;
    put(c,a,w,w_alu(c,dec ? 5 : 0,get(c,a,w),1,w));
    c->cf=cf;
}

static void extended(Decode *d)
{
    XbCpu *c=d->c;
    u32 op=fetch(d,1),w=d->width;
    if (op>=0x80 && op<=0x8f && w==4) {
        u32 rel=fetch(d,4);
        if (w_condition(c,op)) d->pc+=rel;
        return;
    }
    if (!(op>=0x90 && op<=0x9f) && (op&0xf6)!=0xb6 && op!=0xaf && (op&0xf6)!=0xa4) w_opcode(d);
    u32 mod=fetch(d,1);
    Operand a=operand(d,mod,0),b=direct(mod>>3);
    if (op>=0x90 && op<=0x9f) put(c,a,1,w_condition(c,op));
    else if ((op&0xf6)==0xb6) {
        u32 size=1+(op&1),v=get(c,a,size);
        put(c,b,w,(op&8) ? (u32)sign(v,size) : v);
    } else if (op==0xaf) put(c,b,w,w_imul(c,get(c,a,w),get(c,b,w),w));
    else if ((op&0xf6)==0xa4) {
        u32 n=(op&1) ? c->ecx : fetch(d,1);
        put(c,a,w,w_shift(d,8+((op>>3)&1),get(c,a,w),n,get(c,b,w)));
    } else w_opcode(d);
}

static void group(Decode *d,u32 op)
{
    XbCpu *c=d->c;
    u32 w=d->width,mod=fetch(d,1),k=(mod>>3)&7;
    u32 sib_pc=d->pc;
    Operand a=operand(d,mod,op==0x8d),b=direct(k);
    if (op<0x40 || op==0x84 || op==0x85) {
        if (op&2) { Operand t=b; b=a; a=t; }
        u32 func=op<0x40 ? op>>3 : 4;
        u32 r=w_alu(c,func,get(c,a,w),get(c,b,w),w);
        if (op<0x40 && func!=7) put(c,a,w,r);
    } else if (op==0x80 || op==0x81 || op==0x83) {
        u32 imm=op==0x83 ? (u32)(s8)fetch(d,1) : fetch(d,w);
        u32 r=w_alu(c,k,get(c,a,w),imm,w);
        if (k!=7) put(c,a,w,r);
    } else if (op==0x86 || op==0x87) {
        u32 v=get(c,a,w);
        put(c,a,w,get(c,b,w)); put(c,b,w,v);
    } else if (op==0x88 || op==0x89) put(c,a,w,get(c,b,w));
    else if (op==0x8a || op==0x8b) put(c,b,w,get(c,a,w));
    else if (op==0x8c && k<6) put(c,a,a.reg ? w : 2,xb_selector(c,k));
    else if (op==0x8d && !a.reg) put(c,b,w,a.addr);
    else if (op==0x8e && k<6 && k!=1) xb_set_selector(c,k,get(c,a,2));
    else if (op==0x8f && !k) {
        if (!a.reg && (mod&7)==4 && (rd8(sib_pc)&7)==4) a.addr+=w;
        put(c,a,w,pop(c,w));
    } else if ((op==0xc6 || op==0xc7) && !k) put(c,a,w,fetch(d,w));
    else if (op==0x69 || op==0x6b) {
        u32 imm=op==0x69 ? fetch(d,w) : (u32)(s8)fetch(d,1);
        put(c,b,w,w_imul(c,get(c,a,w),imm,w));
    } else if (op==0xc0 || op==0xc1 || (op>=0xd0 && op<=0xd3)) {
        u32 n=op<0xd0 ? fetch(d,1) : op&2 ? c->ecx : 1;
        put(c,a,w,w_shift(d,k,get(c,a,w),n,0));
    } else if (op==0xf6 || op==0xf7) {
        u32 v=get(c,a,w);
        if (!k) w_alu(c,4,v,fetch(d,w),w);
        else if (k==2) put(c,a,w,~v);
        else if (k==3) put(c,a,w,w_alu(c,5,0,v,w));
        else if (k>=4) w_product(d,k,v);
        else w_opcode(d);
    } else if (op>=0xfe && k<=1) incdec(c,a,w,k);
    else if (op==0xff && k==6) push(c,w,get(c,a,w));
    else if (op==0xff && (k==2 || k==4) && w==4) {
        u32 dest=get(c,a,w);
        if (k==2) { push(c,4,d->pc); xb_calli(c,dest,d->start); }
        else d->pc=dest;
    } else w_opcode(d);
}

void w_execute(XbCpu *c,u32 pc)
{
    for (;;) {
        if ((pc>>28)>=8 && (pc>>28)<=10) { xb_call(c,pc); return; }
        w_thread->fault_pc=pc;
        Decode ctx={c,pc,pc,4,0,6},*d=&ctx;
        u32 op;
        for (;;) {
            op=fetch(d,1);
            if (op==0x66) d->width=2;
            else if (op==0xf2 || op==0xf3) d->rep=op;
            else if (op==0x64 || op==0x65) d->segment=op-0x60;
            else if ((op&0xe7)==0x26) d->segment=(op-0x26)/8;
            else break;
        }
        if (!(op&1) && (op<0x40 || (op>=0x80 && op<=0x8a) || (op>=0xa0 && op<=0xaf) ||
            op==0xc0 || op==0xc6 || op==0xd0 || op==0xd2 || op==0xf6 || op==0xfe)) d->width=1;
        u32 w=d->width;
        Operand acc=direct(0),r=direct(op);
        if (op==0x0f) extended(d);
        else if (op<0x40 && (op&7)<=3) group(d,op);
        else if ((op<0x40 && (op&7)<=5) || op==0xa8 || op==0xa9) {
            u32 func=op>=0xa8 ? 4 : op>>3;
            u32 v=w_alu(c,func,c->eax,fetch(d,w),w);
            if (func!=7 && op<0x40) put(c,acc,w,v);
        } else if (op<0x40) w_opcode(d);
        else if (op<0x50) incdec(c,r,w,op&8);
        else if (op<0x58) push(c,w,get(c,r,w));
        else if (op<0x60) put(c,r,w,pop(c,w));
        else if (op==0x68 || op==0x6a) push(c,w,op==0x68 ? fetch(d,w) : (u32)(s8)fetch(d,1));
        else if (op>=0x70 && op<0x80) {
            u32 rel=(u32)(s8)fetch(d,1);
            if (w_condition(c,op)) d->pc+=rel;
        } else if (op>=0x90 && op<=0x97) {
            u32 v=get(c,r,w); put(c,r,w,c->eax); put(c,acc,w,v);
        } else if (op==0x98) put(c,acc,w,(u32)sign(c->eax,w/2));
        else if (op==0x99) put(c,direct(2),w,(u32)(sign(c->eax,w)>>31));
        else if (op>=0xa0 && op<=0xa3) {
            u32 seg=d->segment==6 ? 3 : d->segment;
            if (c->seg_null&(1u<<seg)) w_fail("null selector",pc);
            Operand mem=memory(fetch(d,4)+(seg==4 ? c->fs_base : 0));
            if (op&2) put(c,mem,w,c->eax);
            else put(c,acc,w,get(c,mem,w));
        } else if (op>=0xa4 && op<=0xaf) strings(d,op&~1u);
        else if (op>=0xb0 && op<=0xbf) {
            if (op<0xb8) w=1;
            put(c,r,w,fetch(d,w));
        } else if (op==0xc9 && w==4) { c->esp=c->ebp; c->ebp=pop(c,4); }
        else if ((op==0xc2 || op==0xc3) && w==4) {
            u32 extra=op==0xc2 ? fetch(d,2) : 0;
            w_ret(c->esp); c->esp+=4+extra; return;
        } else if (op>=0xd8 && op<=0xdf) {
            u32 mod=fetch(d,1),addr=mod<0xc0 ? operand(d,mod,0).addr : 0;
            w_x87(d,op,mod,addr);
        } else if (op==0x9b) xb_fwait(c);
        else if (op>=0xe0 && op<=0xe3) {
            u32 rel=(u32)(s8)fetch(d,1);
            if (op==0xe3 ? !c->ecx : --c->ecx && (op==0xe2 || c->zf==(op&1))) d->pc+=rel;
        } else if ((op==0xe8 || op==0xe9 || op==0xeb) && w==4) {
            u32 rel=op==0xeb ? (u32)(s8)fetch(d,1) : fetch(d,4);
            if (op==0xe8) { push(c,4,d->pc); xb_call(c,d->pc+rel); }
            else d->pc+=rel;
        } else if (op==0xfc || op==0xfd) c->df=op&1;
        else if (op==0xf8 || op==0xf9) c->cf=op&1;
        else if (op==0xfa || op==0xfb) w_thread->irq_disabled=!(op&1);
        else if ((op>=0x80 && op<=0x8f) || op==0x69 || op==0x6b || op==0xc0 || op==0xc1 ||
                 op==0xc6 || op==0xc7 || (op>=0xd0 && op<=0xd3) || op==0xf6 || op==0xf7 || op>=0xfe)
            group(d,op);
        else w_opcode(d);
        if (d->pc<=pc) xb_tick(c,c->esp);
        pc=d->pc;
    }
}
