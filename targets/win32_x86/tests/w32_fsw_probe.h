/* Included after the lifted observer fixtures and the Wave B memory stubs. */
#include <io.h>
#include <fcntl.h>
#include <stdio.h>
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr,"row %u line %d\n",row,__LINE__); exit(3); } } while (0)
static u32 row;
void xb_x87_stop(XbCpu *c,const char *why) { (void)c; fprintf(stderr,"%s\n",why); exit(2); }
u32 rd32(u32 a) { return mem[a/4]; }
u32 rd16(u32 a) { u16 v; memcpy(&v,w_ram+a,2); return v; }
void wr32(u32 a,u32 v) { mem[a/4]=v; }
void w_put16(u8 *p,u32 v) { u16 x=(u16)v; memcpy(p,&x,2); }
void wr16(u32 a,u32 v) { w_put16(w_ram+a,v); }
void xb_trap(XbCpu *c,u32 a,u32 n) { (void)c; (void)a; (void)n; exit(4); }
void xb_segment_fault(XbCpu *c) { (void)c; exit(5); }
static u32 watched;
void xb_call(XbCpu *c,u32 a)
{
    if (a==0x1180) { xb_fn_00001180(c); return; }
    /* A watched target might now inspect status before the original reset. */
    CHECK(a==0x10e0 && w_watch);
    watched=xb_fnstsw(c);
    xb_fn_000010e0(c);
}
void xb_import(XbCpu *c,u32 slot,u32 site)
{
    CHECK(slot==0x1200 && site==0x11c2);
    c->eax=xb_fnstsw(c);
    c->esp+=4;
}

static void observers(XbCpu in,u32 expected)
{
    void (*const funcs[])(XbCpu *)={xb_fn_00001000,xb_fn_00001040,xb_fn_00001080,xb_fn_000010c0,
                                    xb_fn_00001100,xb_fn_00001140,xb_fn_000011c0};
    for (u32 i=0;i<7;++i) {
        XbCpu c=in;
        c.ebx=0x400; c.esp=0x700;
        memset(mem,0,sizeof mem);
        funcs[i](&c);
        u32 word=i==2 ? rd16(0x400) : i==3 || i==4 ? rd16(0x404) : c.eax&65535;
        CHECK(word==expected);
        if (i<2) CHECK(c.edx==(u32)!(expected&(i ? XF_C1 : XF_PE)));
        if (i!=4) CHECK(xb_fnstsw(&c)==expected);
    }
}

int main(void)
{
    u64 v[11];
    CHECK(_setmode(_fileno(stdin),_O_BINARY)>=0);
    xb_host_fp();
    u32 seen=0;
    while (fread(v,sizeof v,1,stdin)) {
        ++row;
        XbCpu in={0};
        u32 op=(u32)v[1],top=(u32)v[2],sw=(u32)v[9],cc=(u32)v[10];
        in.fcw=(u32)v[0]; in.ftop=top; in.fsw=XF_C0|XF_C1|XF_C2|XF_ZE;
        for (u32 i=0;i<8;i++) {
            in.st[i].sig=(1ull<<63)+((u64)i<<48);
            in.st[i].se=0x3fff+i;
        }
        for (u32 i=0;i<2;i++) {
            in.st[(top+i)&7].se=(u32)v[3+i*2];
            in.st[(top+i)&7].sig=v[4+i*2];
        }
        in.st[(top+2)&7].sig=1ull<<63;
        in.st[(top+2)&7].se=0x3fff;
        if (op==XB_FDIV) {
            observers(in,sw|(top<<11));
            seen|=sw;
            XbCpu a=in,b=in;
            a.esp=b.esp=0x700;
            xb_fn_00001020(&a);
            xb_fn_00001060(&b);
            CHECK(a.edx==(u32)(((cc&XF_C0)!=0)|(((cc&XF_C2)!=0)<<8)));
            CHECK(a.ebx==(u32)((cc&XF_C3)!=0));
            CHECK(b.edx==(u32)!(cc&(XF_C0|XF_C3)));
            CHECK(a.fsw==b.fsw && a.fsw==(cc&XF_CC));
            for (u32 watch=0;watch<2;watch++) {
                XbCpu reset=in;
                reset.esp=0x700;
                watched=0; w_watch=watch;
                xb_fn_000010a0(&reset);
                w_watch=0;
                CHECK(watched==(watch ? sw|(top<<11) : 0));
                CHECK(!reset.fsw && reset.fempty==255 && reset.esp==0x704);
            }
        }
        for (int dead=0;dead<=1;dead++) {
            XbCpu c=in;
            if (op==6) {
                if (dead) xb_fsqrt_dead(&c); else xb_fsqrt(&c);
            } else if (dead) xb_fop_st_dead(&c,op,0,1);
            else xb_fop_st(&c,op,0,1);
            CHECK(c.ftop==top && !c.fempty && c.fcw==in.fcw);
            for (u32 i=0;i<8;i++) {
                CHECK(c.st[i].se==(i==top ? (u32)v[7] : in.st[i].se));
                CHECK(c.st[i].sig==(i==top ? v[8] : in.st[i].sig));
            }
            CHECK(!((c.fsw^sw)&(dead ? ~(XF_C1|XF_PE) : ~0u)));
            xb_fcom_st(&c,2,0);
            u32 ah=xb_fnstsw(&c)>>8;
            CHECK((ah&0x45)==((cc>>8)&0x45));
            CHECK(!(ah&0x41)==!((cc>>8)&0x41));
            CHECK((c.fsw&XF_CC)==(cc&XF_CC));
        }
    }
    CHECK(feof(stdin) && row>2000 && (seen&(XF_PE|XF_C1))==(XF_PE|XF_C1));
    return 0;
}
