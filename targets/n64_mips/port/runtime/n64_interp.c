#include "n64.h"
void record_word(u32 pc,u32 w);

static u32 step(Cpu *c,int delay) {
    u32 pc=c->pc, w=(u32)rd(c,pc,4), op=w>>26, f=w&63;
    u32 s=w>>21&31,t=w>>16&31,d=w>>11&31,h=w>>6&31;
    u64 *r=c->r,a=r[s],b=r[t],imm=(u64)(s64)(s16)w;
    u32 ea=(u32)(a+imm), target=pc+4+4*(u32)imm;
    int take=0,likely=0;
    record_word(pc,w);
    fallback++;
    /* The OS uses a COP1 unusable trap to start saving this thread's FPRs. */
    if ((op==17 || op==49 || op==53 || op==57 || op==61) && !(c->cp[12]&0x20000000)) {
        exception(c,11,delay);
        return 1;
    }
    switch (op) {
    case 0:
        switch (f) {
        case 0: r[d]=sx(b<<h); break;
        case 2: r[d]=sx((u32)b>>h); break;
        case 3: r[d]=sx((u32)((s32)b>>h)); break;
        case 4: r[d]=sx(b<<(a&31)); break;
        case 6: r[d]=sx((u32)b>>(a&31)); break;
        case 7: r[d]=sx((u32)((s32)b>>(a&31))); break;
        case 8: case 9:
            target=(u32)a; take=1;
            if (f==9) r[d]=sx(pc+8);
            goto branch;
        case 12: c->fault=8; break;
        case 13: c->fault=9; break;
        case 15: break;
        case 16: r[d]=c->hi; break;
        case 17: c->hi=a; break;
        case 18: r[d]=c->lo; break;
        case 19: c->lo=a; break;
        case 20: r[d]=b<<(a&63); break;
        case 22: r[d]=b>>(a&63); break;
        case 23: r[d]=(u64)((s64)b>>(a&63)); break;
        case 24: case 25: case 28: case 29: mips_mult(c,a,b,f>=28,f&1); break;
        case 26: mips_div32(c,a,b); break;
        case 27: mips_divu32(c,a,b); break;
        case 30: mips_ddiv64(c,a,b); break;
        case 31: mips_ddivu64(c,a,b); break;
        case 32: case 34: case 44: case 46: r[d]=mips_add(c,a,b,f>=44,f&2); break;
        case 33: r[d]=sx(a+b); break;
        case 35: r[d]=sx(a-b); break;
        case 36: r[d]=a&b; break;
        case 37: r[d]=a|b; break;
        case 38: r[d]=a^b; break;
        case 39: r[d]=~(a|b); break;
        case 42: r[d]=(s64)a<(s64)b; break;
        case 43: r[d]=a<b; break;
        case 45: r[d]=a+b; break;
        case 47: r[d]=a-b; break;
        case 48: case 49: case 50: case 51: case 52: case 54: goto trap;
        case 56: case 60: r[d]=b<<(h+((f&4)<<3)); break;
        case 58: case 62: r[d]=b>>(h+((f&4)<<3)); break;
        case 59: case 63: r[d]=(u64)((s64)b>>(h+((f&4)<<3))); break;
        default: c->fault=10;
        }
        break;
    case 1:
        if (t&8) {
            f=t; b=imm;
trap:
            switch (f&7) {
            case 0: take=(s64)a>=(s64)b; break;
            case 1: take=a>=b; break;
            case 2: take=(s64)a<(s64)b; break;
            case 3: take=a<b; break;
            case 4: take=a==b; break;
            case 6: take=a!=b; break;
            }
            if (take) c->fault=13;
            break;
        }
        take=((s64)a>=0)==(int)(t&1);
        likely=t&2;
        if (t&16) r[31]=sx(pc+8);
        goto branch;
    case 2: case 3:
        target=((pc+4)&0xf0000000)|((w&0x3ffffff)<<2);
        take=1;
        if (op==3) r[31]=sx(pc+8);
        goto branch;
    case 4: case 5: case 6: case 7: case 20: case 21: case 22: case 23:
        likely=op&16;
        take=op&2?(s64)a<=0:a==b;
        if (op&1) take=!take;
        goto branch;
    case 8: case 24: r[t]=mips_add(c,a,imm,op==24,0); break;
    case 9: r[t]=sx(a+imm); break;
    case 10: r[t]=(s64)a<(s64)imm; break;
    case 11: r[t]=a<imm; break;
    case 12: r[t]=a&(w&65535); break;
    case 13: r[t]=a|(w&65535); break;
    case 14: r[t]=a^(w&65535); break;
    case 15: r[t]=sx(w<<16); break;
    case 16:
        if (s<2) r[t]=s?c->cp[d]:sx(c->cp[d]);
        else if (s==4 || s==5) tc_cp_write(c,d,b);
        else if (s==16 && f==24) {
            c->pc=(u32)c->cp[(c->cp[12]&4)?30:14];
            c->cp[12]&=(c->cp[12]&4)?~4ull:~2ull;
            c->reserved=UINT32_MAX;
            return 1;
        } else if (s==16) tc_tlb(c,f);
        else c->fault=10;
        break;
    case 17:
        if (s<2) r[t]=s?fp_get(c,d,64):sx(fp_get(c,d,32));
        else if (s==2) r[t]=d==31?sx(c->fcsr):0xa00;
        else if (s==4 || s==5) fp_set(c,d,s==4?32:64,b);
        else if (s==6) { if (d==31) c->fcsr=(u32)b&0x183ffff; }
        else if (s==8) {
            take=((c->fcsr>>23)&1)==(t&1);
            likely=t&2;
            goto branch;
        } else mips_fp(c,s,t,d,h,f);
        break;
    case 25: r[t]=a+imm; break;
    case 26: r[t]=mips_ldl(c,ea,b); break;
    case 27: r[t]=mips_ldr(c,ea,b); break;
    case 32: r[t]=(u64)(s64)(int8_t)rd(c,ea,1); break;
    case 33: r[t]=(u64)(s64)(s16)rd(c,ea,2); break;
    case 34: r[t]=mips_lwl(c,ea,b); break;
    case 35: r[t]=sx(rd(c,ea,4)); break;
    case 36: r[t]=rd(c,ea,1); break;
    case 37: r[t]=rd(c,ea,2); break;
    case 38: r[t]=mips_lwr(c,ea,b); break;
    case 39: r[t]=rd(c,ea,4); break;
    case 40: wr(c,ea,1,b); break;
    case 41: wr(c,ea,2,b); break;
    case 42: mips_swl(c,ea,b); break;
    case 43: wr(c,ea,4,b); break;
    case 44: mips_sdl(c,ea,b); break;
    case 45: mips_sdr(c,ea,b); break;
    case 46: mips_swr(c,ea,b); break;
    case 47: break;
    case 48: case 52: r[t]=reserve(c,ea,op==48?4:8); break;
    case 49: fp_set(c,t,32,rd(c,ea,4)); break;
    case 53: fp_set(c,t,64,rd(c,ea,8)); break;
    case 55: r[t]=rd(c,ea,8); break;
    case 56: case 60: r[t]=conditional(c,ea,op==56?4:8,b); break;
    case 57: wr(c,ea,4,fp_get(c,t,32)); break;
    case 61: wr(c,ea,8,fp_get(c,t,64)); break;
    case 63: wr(c,ea,8,b); break;
    default: c->fault=10;
    }
    r[0]=0;
    if (c->fault) exception(c,c->fault,delay);
    else c->pc=pc+4;
    return 1;
branch:
    if (delay) { exception(c,10,1); return 1; }
    r[0]=0;
    c->pc=pc+4;
    if (take || !likely) {
        step(c,1);
        if (c->pc!=pc+8) return 2;
    } else { c->pc=pc+8; return 1; }
    if (take) c->pc=target;
    return 2;
}

u32 interpret(Cpu *c) { return step(c,0); }
