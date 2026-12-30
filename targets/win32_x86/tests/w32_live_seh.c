/* Synthetic nested fixed frames. Exercise search separately from unwind,
 * and make a negative filter repair the faulting page before retry. */
#include "w32_fixture.h"
#include "base.h"
#include "w32_loader.h"

enum { OUTER=0x101040, INNER=0x101060, WALKER=0x1011f0, PAGE_VA=0x30010000 };
static const XbSehScope levels[]={{UINT32_MAX,0x101080,0x101084},{0,0,0x101088}};
static u32 cleaned;
static int mode(const char *name) { return !strcmp(host_arg("--fault"),name); }

static void body(XbCpu *c,u32 pc)
{
    if (pc==OUTER || pc==INNER) {
        u32 node=c->esp-20;
        wr32(node+16,c->ebp);
        wr32(node,rd32(c->fs_base));
        wr32(node+4,WALKER); wr32(node+8,0x105020); wr32(node+12,1);
        wr32(c->fs_base,node);
        c->ebp=node+16; c->esp=node-16; wr32(node-8,c->esp);
        if (mode("stack")) wr32(node-8,node+4);
        if (pc==OUTER) {
            w_callback(INNER,NULL,0,0);
            w_fail("outer failed to land",pc);
        }
        c->eax=0xfeed; c->cf=1;
        w_thread->fault_pc=pc+1;
        wr32(PAGE_VA,42);
        CHECK(mode("resume") && rd32(PAGE_VA)==42 && c->eax==0xfeed && c->cf && !cleaned);
        CHECK(rd32(node+12)==1);
    } else if (pc==0x101080) {
        u32 ptr=rd32(c->ebp-20),record=rd32(ptr),ctx=rd32(ptr+4);
        CHECK(rd32(c->esp)==W_END && !cleaned);
        CHECK(rd32(record)==0xc0000005 && rd32(record+12)==INNER+1);
        CHECK(rd32(record+16)==2 && rd32(record+20)==1 && rd32(record+24)==PAGE_VA);
        CHECK(rd32(ctx)==0x10007 && rd32(ctx+184)==INNER+1 && rd32(ctx+176)==0xfeed);
        CHECK(rd32(ctx+180)==rd32(c->fs_base)+16 && rd32(ctx+196)==rd32(c->fs_base)-16);
        CHECK(rd32(ctx+192)&1);
        if (mode("resume")) { w_map(PAGE_VA,4096,4,0); c->eax=UINT32_MAX; }
        else c->eax=mode("stack") || (mode("nested") && rd32(c->fs_base)!=c->ebp-16);
        c->esp+=4;
        return;
    } else if (pc==0x101088) {
        CHECK(rd32(c->esp)==W_END && rd32(c->ebp-4)==0);
        CHECK(rd32(rd32(rd32(c->ebp-20))+4)==2);
        cleaned=cleaned*10+(rd32(c->ebp-16)==UINT32_MAX ? 2u : 1u);
        c->esp+=4;
        return;
    } else {
        CHECK(pc==0x101084 && cleaned==12 && w_thread->target==OUTER);
        CHECK(rd32(c->ebp-4)==UINT32_MAX);
        c->esp=rd32(c->ebp-24);
        CHECK(c->esp==c->ebp-32);
    }
    wr32(c->fs_base,rd32(c->ebp-16));
    c->esp=c->ebp+4; c->ebp=rd32(c->ebp);
    w_abi(c,73,0);
}

void xb_fn_00101040(XbCpu *c)
{
    static const XbSehOwner desc={OUTER,WALKER,0x105020,2,levels,body,0,{0}};
    w_seh_enter(c,&desc);
}

void xb_fn_00101060(XbCpu *c)
{
    static const XbSehOwner desc={INNER,WALKER,0x105020,2,levels,body,0,{0}};
    w_seh_enter(c,&desc);
}

/* The C runtime's own frame around main() or a thread only ends the process,
 * so code under it stays fast. A near copy may recover, so it does not. */
static void last_resort(void)
{
    static const u8 filter[]={0x8b,0x45,0xec,0x8b,8,0x8b,9,0x89,0x4d,0xe4,0x50,0x51,0xe8,1,2,3,4,0x59,0x59,0xc3};
    static const u8 leave[]={0x8b,0x65,0xe8,0xff,0x75,0xe4,0xe8},stay[]={0x8b,0x65,0xe8,0x33,0xc0,0x90,0x90};
    static const XbSehScope end={UINT32_MAX,0x105140,0x105160},back={UINT32_MAX,0x105140,0x105180};
    static const XbSehScope two[]={{UINT32_MAX,0x105140,0x105160},{0,0x105140,0x105160}};
    static const XbSehOwner frames[]={{0x101140,WALKER,0,1,&end,body,0,{0}},{0x101150,WALKER,0,1,&back,body,0,{0}},
                                      {0x101160,WALKER,0,2,two,body,0,{0}}};
    memcpy(w_ptr(0x105140,sizeof filter,1),filter,sizeof filter);
    memcpy(w_ptr(0x105160,sizeof leave,1),leave,sizeof leave);
    memcpy(w_ptr(0x105180,sizeof stay,1),stay,sizeof stay);
    for (u32 i=0;i<6;++i) CHECK(w_seh_precise(frames+i%3)==(i%3!=0));

    static const u8 linked[]={0x8b,0x65,0xe8,0x8b,0x7d,0xdc,0x83,0x7d,0xe4,0,0x75,6,0x57,
        0xe8,1,2,3,4,0xe8,5,6,7,8,0x83,0x4d,0xfc,0xff,0x8b,0xc7};
    static const u8 imported[]={0x8b,0x65,0xe8,0x8b,0x75,0xd4,0x83,0x7d,0xe4,0,0x75,7,0x56,
        0xff,0x15,1,2,3,4,0xff,0x15,5,6,7,8,0x83,0x4d,0xfc,0xff,0x8b,0xc6};
    static const XbSehScope startup={UINT32_MAX,0x105190,0x1051a4};
    static const XbSehOwner variants[]={
        {0x101000,WALKER,0,1,&startup,body,0,{0}}, {0x101000,WALKER,0,1,&startup,body,0,{0}},
        {0x101010,WALKER,0,1,&startup,body,0,{0}}, {0x101000,WALKER,0,1,&startup,body,0,{0}},
        {0x101000,WALKER,0,1,&startup,body,0,{0}}};
    memcpy(w_ptr(startup.filter,sizeof filter,1),filter,sizeof filter);
    wr8(startup.filter+9,0xdc);
    memcpy(w_ptr(startup.handler,sizeof linked,1),linked,sizeof linked);
    CHECK(!w_seh_precise(variants));
    memcpy(w_ptr(startup.handler,sizeof imported,1),imported,sizeof imported);
    CHECK(w_seh_precise(variants+1)); /* wrong exception local */
    wr8(startup.filter+9,0xd4);
    CHECK(w_seh_precise(variants+2)); /* not process entry */
    CHECK(!w_seh_precise(variants+3));
    wr8(startup.handler+11,6);
    CHECK(w_seh_precise(variants+4)); /* branch into the previous call */
}

void xb_fn_00101000(XbCpu *c)
{
    u32 sp=c->esp,head=rd32(c->fs_base);
    if (mode("unmapped")) { w_thread->fault_pc=0x101000; rd32(0x71000000); }
    if (mode("bad")) wr32(0x105084,0);
    for (u32 i=0;i<2;++i) {
        c->esp=sp-8;
        wr32(c->esp,W_END); wr32(c->esp+4,i ? (mode("resume") ? 0 : 0x71000000) : 0x105000);
        c->ebp=0x1234; c->ebx=21; c->esi=22; c->edi=23;
        w_invoke(c,0x101100,0x101000);
        CHECK(c->eax==1-i && c->esp==sp && c->ebp==0x1234 && rd32(c->fs_base)==head);
        CHECK(c->ebx==21 && c->esi==22 && c->edi==23 && w_thread->depth[0]==1);
    }
    memcpy(w_ptr(0x105020,sizeof levels,1),levels,sizeof levels);
    CHECK(w_callback(mode("nested") ? OUTER : INNER,NULL,0,0)==73);
    CHECK(rd32(c->fs_base)==head && c->esp==sp && w_thread->depth[0]==1);
    CHECK(!w_scope_current() && !w_thread->seh_depth);
    last_resort();
    fprintf(stderr,"%s\n",cleaned ? "unwound" : "resumed");
    w_abi(c,0,0);
}
