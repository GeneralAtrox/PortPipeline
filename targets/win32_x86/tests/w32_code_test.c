#include "w32_fixture.h"

/* Check optimized arithmetic and stores against the full limb kernel,
 * including alignment gaps either side of a whole limb and cancellation. */
static void check_rounding(void)
{
    static const u32 gaps[]={0,1,2,11,12,40,63,64,65,127,128,129};
    static const u32 modes[]={0,2,3,7,11,15,14,4,6,8,10,12};
    static const u32 ops[]={XB_FADD,XB_FSUB,XB_FSUBR,XB_FMUL,XB_FDIV,XB_FDIVR};
    const u64 top=1ull<<63;
    XbCpu c={0};
    u64 state=73;
    for (u32 i=0;i<sizeof modes/sizeof modes[0];++i) {
        c.fcw=0x7f|(modes[i]<<8);
        u32 pc=modes[i]&3,shift=pc==0 ? 40 : pc==2 ? 11 : 0;
        for (u32 j=0;j<4096;++j) {
            state=state*6364136223846793005ull+1;
            XbF80 a={top|(state>>shift<<shift),16383u|((j&1)<<15)};
            state=state*6364136223846793005ull+1;
            XbF80 b={top|(state>>shift<<shift),(16383u-gaps[(j>>2)%12])|((j&2)<<14)};
            if (j&64) a.sig=top;
            if (j&128) b.sig=top;
            if (j&256) b.sig=UINT64_MAX<<shift;
            XbRes root=xbn_sqrt(&c,a);
            c.st[0]=a; c.fsw=0;
            xb_fsqrt(&c);
            CHECK(c.st[0].sig==root.v.sig && c.st[0].se==root.v.se);
            CHECK(c.fsw==(root.fl|(root.up ? XF_C1 : 0)));
            for (u32 k=0;k<sizeof ops/sizeof ops[0];++k) {
                u32 op=ops[k],fl,up;
                XbRes r=op==XB_FSUBR ? xbn_arith(&c,XB_FSUB,b,a,0) :
                        op==XB_FDIVR ? xbn_arith(&c,XB_FDIV,b,a,0) : xbn_arith(&c,op,a,b,0);
                c.st[0]=a; c.st[1]=b; c.fsw=0;
                u64 integer=xbn_to_int(&c,a,32,&fl,&up);
                CHECK(xb_fist(&c,32)==integer && c.fsw==(fl|(up ? XF_C1 : 0)));
                c.fsw=0;
                xb_fop_st(&c,op,0,1);
                CHECK(c.st[0].sig==r.v.sig && c.st[0].se==r.v.se);
                CHECK(c.fsw==(r.fl|(r.up ? XF_C1 : 0)));
                c.fsw=0;
                u64 bits=xbn_to_ieee(&c,r.v,24,8,&fl,&up);
                CHECK(xb_fst32(&c)==bits && c.fsw==(fl|(up ? XF_C1 : 0)));
            }
        }
    }
}

void test_code(void)
{
    check_rounding();
    u32 code=w_base+0x6000,old=w_alloc(8);
    CHECK(w_callback(w_base+0x1090,NULL,0,0)==0x27f);
    CHECK(w_callback(code,NULL,0,0)==7);
    CHECK(CALL(VirtualProtect,code,128,64,old) && rd32(old)==32);
    CHECK(!w_direct(code,4,1) && w_direct(code,4,0)==w_span(code,4,0));
    CHECK(!w_direct(code+4094,4,0) && !w_direct(UINT32_MAX,1,0));
    CHECK(w_direct(old,4,1)==w_span(old,4,1));
    u32 data=w_alloc(12288);
    u32 edge=(data+4095)&~4095u;
    for (u32 n=0;n<=8;++n) {
        u32 at=edge+4096-n;
        w32_w64(at,0x0123456789abcdefull);
        CHECK(w32_r64(at)==0x0123456789abcdefull);
        CHECK(rd32(at)==0x89abcdef && rd32(at+4)==0x01234567);
        CHECK(!!w_direct(at,8,1)==(n==0 || n==8));
    }
    u32 gen=w_generation[code>>12];
    wr8(code+1,19);
    CHECK(w_generation[code>>12]>gen && w_callback(code,NULL,0,0)==19);
    CHECK(CALL(VirtualProtect,code,128,4,old) && rd32(old)==64);
    /* push continuation; push case; jmp handler. RET twice and call a
     * compiled shard, then run SHRD and an indexed SIB memory operand. */
    u32 p=code+32;
    wr8(p,0x68); wr32(p+1,p+32);
    wr8(p+5,0x68); wr32(p+6,p+24);
    wr8(p+10,0xeb); wr8(p+11,4);
    wr8(p+16,0xb8); wr32(p+17,9); wr8(p+21,0xc3);
    wr8(p+24,0x40); wr8(p+25,0xc3);
    wr8(p+32,0x83); wr8(p+33,0xc0); wr8(p+34,5); wr8(p+35,0xc3);
    CHECK(w_callback(p,NULL,0,0)==15);
    wr8(p+16,0xe8); wr32(p+17,w_base+0x1050-(p+21));
    CHECK(w_callback(p,NULL,0,0)==508);
    const u8 body[]={0xb9,1,0,0,0,0x8b,0x04,0x8d,0,0,0,0,0x31,0xd2,0x0f,0xac,0xd0,1,0xc3};
    memcpy(w_ptr(p,sizeof body,1),body,sizeof body);
    wr32(p+8,old); wr32(old+4,86);
    CHECK(w_callback(p,NULL,0,0)==43);
    /* An indirect x87 case drops its argument and returns negative pi. */
    const u8 fp[]={0xd9,0xe8,0xdd,0xd8,0xd9,0xeb,0xd9,0xe0,0xc3};
    memcpy(w_ptr(p,sizeof fp,1),fp,sizeof fp);
    XbCpu probe=w_thread->cpu;
    probe.esp-=4;
    wr32(probe.esp,W_END);
    w_execute(&probe,p);
    CHECK(w_thread->ret==W_END && xb_fst32(&probe)==0xc0490fdbu);
    xb_fpop(&probe);
    CHECK(probe.ftop==w_thread->cpu.ftop && probe.fempty==w_thread->cpu.fempty);
    /* Memory, reversed, popping and transfer forms: FNINIT, FILD 6, FLD 1.5
     * twice, FSUBRP, FDIVP, FCOMI, FNSTSW, FNCLEX and FISTP. */
    const u8 more[]={0xdb,0xe3,0xdf,5,0,0,0,0,0xd9,5,0,0,0,0,0xdd,5,0,0,0,0,0xdc,0xc1,0xde,0xe1,
        0xde,0xf9,0xdb,0xf0,0x0f,0x97,0xc2,0xdf,0xe0,0xdb,0xe2,0xdb,0x1d,0,0,0,0,0x9b,0xc3};
    memcpy(w_ptr(p,sizeof more,1),more,sizeof more);
    u32 cell=w_alloc(24);
    wr16(cell,6); wr32(cell+4,0x3fc00000); w32_w64(cell+8,0x3ff8000000000000ull);
    wr32(p+4,cell); wr32(p+10,cell+4); wr32(p+16,cell+8); wr32(p+37,cell+16);
    probe=w_thread->cpu;
    probe.esp-=4; probe.edx=9;
    wr32(probe.esp,W_END);
    w_execute(&probe,p);
    /* 1.5 - (1.5 + 1.5) is -1.5, and 6 divided by it is exactly -4. */
    CHECK(probe.fempty==255 && !(probe.fsw&255) && !probe.edx);
    CHECK((s32)rd32(cell+16)==-4);
    /* The guest itself writes an operand and falls through into it. */
    wr8(p,0xc6); wr8(p+1,5); wr32(p+2,p+8); wr8(p+6,37);
    wr8(p+7,0xb8); wr32(p+8,9); wr8(p+12,0xc3);
    CHECK(w_callback(p,NULL,0,0)==37 && rd8(p+8)==37);
    CHECK(CALL(VirtualProtect,code,128,32,old) && w_callback(p+7,NULL,0,0)==37);
}
