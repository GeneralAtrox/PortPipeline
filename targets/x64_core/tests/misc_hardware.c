/* MASM runs only the synthetic instructions from test_misc_hardware.py. */
#include <windows.h>
#include <stdio.h>
struct X64Cpu;
static unsigned char *mapped(struct X64Cpu *,unsigned long long,unsigned,int);
#define X64_VIEW_PTR(v,a,n,wr) mapped((v)->cpu,a,n,wr)
#include "x64_cpu.h"
#include "oracle_profile.h"

typedef struct State {
    u64 r[9],flags;
    u32 mx,host;
    u64 stack,vec[3][4];
} State;
_Static_assert(offsetof(State,vec)==96 && offsetof(State,mx)==80,"MASM layout");
enum { BASIC, STACK, STRING, XLAT, PAIR, INDEX, HALF, SHA, VAES, VPCL };
typedef struct Case {
    const char *label;
    void (*native)(State *);
    void (*plain)(X64Cpu *),(*frame)(X64Cpu *);
    unsigned mode,width,narrow,clear;
} Case;

enum { RAM_SIZE=1024 };
static u8 *ram;
static __declspec(align(64)) u8 initial[RAM_SIZE],guest[RAM_SIZE];
static u64 origin;
static u8 *mapped(X64Cpu *cpu,u64 a,u32 n,int wr)
{
    (void)cpu;(void)wr;
    if(n>RAM_SIZE || a-origin>RAM_SIZE-n) abort();
    return guest+(a-origin);
}
static inline X64View x64_view(X64Cpu *cpu){X64View v={0};v.cpu=cpu;return v;}
#include "misc.inc"

static const u64 edges[]={
    0,1,UINT64_MAX,0x7f,0x80,0xff,0x7fff,0x8000,0xffff,0x7fffffff,0x80000000,0xffffffff,
    INT64_MAX,0x8000000000000000,0x5555555555555555,0xaaaaaaaaaaaaaaaa,0x123456789abcdef0
};
static const u32 floats[]={
    0,0x80000000,1,0x807fffff,0x00800000,0x33000000,0x33000001,0xb3000001,
    0x33800000,0x387fe000,0x38800000,0x3f801000,0xbf803000,0x477fe000,0x477ff000,
    0xc77ff000,0x7f7fffff,0x7f800000,0xff800000,0x7fc12345,0xff812345,0x7f800001,
    0x7c017e01,0xfc007c00,0x80010001,0x03ff0400
};
static u64 seed=913721;
static u64 next(void){seed^=seed<<13;seed^=seed>>7;seed^=seed<<17;return seed;}

static void prepare(const Case *op,State *s,unsigned j)
{
    static const int indices[]={-255,-129,-65,-64,-17,-1,0,1,15,16,31,32,63,64,127,255};
    const u64 base=(u64)ram,upper=op->narrow?0x1234567800000000ull:0;
    unsigned a=j/16,b=j%16;
    for(unsigned n=0;n<RAM_SIZE;n+=8){u64 v=next();memcpy(initial+n,&v,8);}
    for(unsigned n=0;n<9;n++) s->r[n]=next();
    for(unsigned n=0;n<3;n++) for(unsigned k=0;k<4;k++) s->vec[n][k]=next();
    s->r[0]=edges[a%_countof(edges)];
    s->r[1]=edges[(a+b)%_countof(edges)];
    s->r[6]=base+256;
    s->r[7]=base+512;
    s->r[8]=base+768;
    /* Vary each status flag independently, including false CMOV conditions. */
    s->flags=0x202u|((j&1)?1024u:0u)|((j&2)?CF:0u)|((j&4)?OF:0u)|((j&8)?SF:0u)|
             ((j&16)?PF:0u)|((j&32)?AF:0u)|((j&64)?ZF:0u);
    s->mx=0x1f80u|((j&3)<<13)|((j&4)?0x8000u:0)|((j&8)?0x40u:0);
    memcpy(initial+768,s->r,8);
    switch(op->mode){
    case INDEX: s->r[1]=(u64)(s64)indices[b];break;
    case PAIR:
        memcpy(initial+776,&s->r[2],8);
        initial[768+(a%16)]^=(u8)(a&1);
        break;
    case XLAT: s->r[3]=upper|(base+32);break;
    case STACK: {
        /* Do not set TF, AC or NT. Try to change IF, IOPL and reserved bits. */
        u64 f=0x303028u|((~s->flags)&0xcd5u);
        s->r[8]=base;
        memcpy(initial+64,&f,8);
        break;
    }
    case STRING: {
        unsigned n=op->width;
        s->r[1]=upper|(a%5==0?0:a%5==1?1:6);
        s->r[6]|=upper;
        if(a%5>=2 && b>=10) s->r[7]=s->r[6]+(b<12?0:b<14?1:UINT64_MAX);
        else {
            for(unsigned k=0;k<6;k++){
                unsigned d=(j&1)?0u-k*n:k*n;
                const void *v=strstr(op->label,"scas")?(const void *)s->r:initial+(256+d);
                memcpy(initial+(512+d),v,n);
                if((k==2) != !!(b&2)) initial[512+d]^=0x81;
            }
        }
        s->r[7]|=upper;
        break;
    }
    case HALF:
        for(unsigned k=0;k<8;k++){
            u32 v=floats[(a<_countof(floats)?a+k:a)%_countof(floats)];
            memcpy((u8 *)s->vec[1]+4*k,&v,4);
        }
        memcpy(initial+256,s->vec[1],32);
        break;
    default: break;
    }
}

static unsigned checks,errors;
static void check(const Case *op,unsigned j,unsigned *reported)
{
    State in={0},out;
    prepare(op,&in,j);
    out=in;
    memcpy(ram,initial,RAM_SIZE);
    op->native(&out);
    origin=(u64)ram;
    if(op->mode==STACK){
        origin=out.stack;
        in.r[4]=origin+64;
        in.r[5]=origin+96;
    }
    for(unsigned side=0;side<2;side++){
        X64Cpu c;
        x64_init(&c);
        c.map=mapped;
        c.rip=0x1000;
        c.flags=(u32)in.flags;
        c.fp.mxcsr=in.mx;
        memcpy(c.r,in.r,sizeof in.r);
        memcpy(guest,initial,RAM_SIZE);
        for(unsigned k=0;k<3;k++){
            memcpy(c.ymm[k].b,in.vec[k],32);
            memset(c.ymm[k].b+32,0xa5,32);
        }
        (side?op->frame:op->plain)(&c);
        int wrong=c.trap || c.flags!=out.flags || c.fp.mxcsr!=out.mx ||
            memcmp(c.r,out.r,sizeof out.r) || memcmp(guest,ram,RAM_SIZE);
        for(unsigned k=0;k<3;k++){
            wrong|=!!memcmp(c.ymm[k].b,out.vec[k],32);
            /* This host has YMM. Separately check architectural ZMM upper bits. */
            u8 high=(!k && op->clear)?0:0xa5;
            for(unsigned h=32;h<64;h++) wrong|=c.ymm[k].b[h]!=high;
        }
        checks++;
        if(!wrong) continue;
        errors++;
        if(*reported&(1u<<side)) continue;
        *reported|=1u<<side;
        printf("%s #%u side%u flags %x/%llx mx %x/%x mem %d",op->label,j,side,c.flags,
               out.flags,c.fp.mxcsr,out.mx,memcmp(guest,ram,RAM_SIZE));
        for(unsigned k=0;k<9;k++) if(c.r[k]!=out.r[k]) printf(" r%u %llx/%llx",k,c.r[k],out.r[k]);
        puts("");
    }
}

int main(void)
{
    int id[4];
    unsigned forms=0;
    printf("Intel P-core %d ",pin_profile());
    __cpuid(id,1);
    printf("CPUID.1 ECX=%08x XCR0=%llx ",(u32)id[2],_xgetbv(0));
    __cpuid(id,(int)0x80000001u);
    printf("extended ECX=%08x ",(u32)id[2]);
    __cpuidex(id,7,0);
    printf("CPUID.7 EBX=%08x ECX=%08x EDX=%08x\n",(u32)id[1],(u32)id[2],(u32)id[3]);
    for(u64 a=0x10000000;a<0x70000000 && !ram;a+=65536)
        ram=VirtualAlloc((void *)a,RAM_SIZE,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    if(!ram) return 2;
    for(unsigned k=0;k<_countof(cases);k++){
        const Case *op=cases+k;
        if((op->mode==SHA && !(id[1]&(1<<29))) || (op->mode==VAES && !(id[2]&(1<<9))) ||
           (op->mode==VPCL && !(id[2]&(1<<10)))) continue;
        unsigned reported=0;
        forms++;
        unsigned count=op->mode==HALF?32:16;
        for(unsigned j=0;j<count*_countof(floats);j++) check(op,j,&reported);
    }
    VirtualFree(ram,0,MEM_RELEASE);
    printf("%u native forms, %u comparisons, %u mismatches\n",forms,checks,errors);
    return errors!=0;
}
