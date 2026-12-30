/* Headless PE32 synthetic guest for the interprocedural fast ABI. */
#include <windows.h>
#include "w32_fixture.h"
#include "w32_calls.h"
#include "w32_history.h"
#include "w32_fast.h"

#ifndef W32_VERIFY_LEAVES
int w_verify_leaves;
#endif
static const u32 vectors[][12]={
/* VECTORS */
};

enum { OBJ=0x102000, TABLE=0x102040, GET=0x101100, OTHER=0x101120, END_PC=0x101eee };
void xb_fn_00101800(XbCpu *);
u64 xb_f_00101400(XbCpu *,u32,u32,u32);

static void init(XbCpu *c,u32 sp,u32 arg)
{
    c->eax=0x80; c->ecx=OBJ; c->edx=arg; c->esp=sp;
    c->ebx=11; c->ebp=22; c->esi=33; c->edi=44;
    c->cf=c->pf=c->af=c->zf=c->sf=c->of=1;
    wr32(sp,END_PC);
    wr32(OBJ,TABLE); wr32(OBJ+4,23); wr32(OBJ+8,37); wr32(OBJ+12,47);
    wr32(TABLE,GET);
}

static void leaves(XbCpu *c,u32 sp)
{
    for (u32 i=0;i<sizeof vectors/sizeof *vectors;++i) {
        const u32 *v=vectors[i];
        XbCpu result={0};
        for (int mode=0;mode<2;++mode) {
            w_verify_leaves=mode;
            init(c,sp,v[1]);
            wr32(sp-4*(1+(v[0]-0x101280)/32),0xcafef00d);
            w_invoke(c,v[0],19);
            CHECK(c->esp==sp+4 && w_thread->ret==END_PC);
            u32 actual[]={c->eax,c->ecx,c->edx,c->ebx,c->ebp,c->esi,c->edi,rd32(OBJ+4),rd32(OBJ+8),rd32(OBJ+12)};
            CHECK(!memcmp(actual,v+2,sizeof actual));
            CHECK(c->cf && c->pf && c->af && c->zf && c->sf && c->of);
            if (!mode) {
                result=*c;
                CHECK(rd32(sp-4*(1+(v[0]-0x101280)/32))==0xcafef00d);
            } else CHECK(!memcmp(c,&result,sizeof result));
        }
    }
    w_verify_leaves=0;
    /* This object aliases the omitted return slot. Force a real CALL. */
    init(c,sp,0);
    c->ecx=sp-8;
    w_invoke(c,0x101280,19);
    CHECK(c->eax==0x101285 && c->esp==sp+4);
}

static void direct(XbCpu *c,u32 sp)
{
    for (u32 addr=0x101880;addr<=0x1018a0;addr+=32) {
        init(c,sp,42);
        w_invoke(c,addr,19);
        CHECK(c->eax==42 && c->esp==sp+4 && w_thread->ret==END_PC);
    }
    init(c,sp,19);
    w_invoke(c,0x101360,19);
    CHECK(c->eax==42+0xaa && c->esp==sp+4);
    CHECK(c->ebx==17 && c->esi==34 && c->edi==51 && c->ebp==68);
    init(c,sp,19);
    c->ecx=c->edx=c->esp=0;
    u64 value=xb_f_00101400(c,sp,OBJ,19);
    CHECK(value==(((u64)(sp+4)<<32)|(42+405)) && w_thread->ret==END_PC);
    init(c,sp,19);
    for (int i=0;i<6;++i) {
        wr32(TABLE,i%3==2 ? OTHER : GET);
        c->esp=sp;
        w_invoke(c,0x101390,19);
        CHECK(c->eax==(i%3==2 ? 37u : 23u) && c->esp==sp+4);
    }
}

static void cache(XbCpu *c,u32 sp)
{
    WFastIC ic={0};
    init(c,sp,19);
    u32 before=w_thread->depth[0];
    for (int i=0;i<3;++i) {
        u32 target=i==2 ? OTHER : GET;
        u64 v=w_icall(c,target,37,END_PC,&ic,sp,OBJ,19);
        CHECK((u32)v==(i==2 ? 37u : 23u) && (v>>32)==sp+4);
        CHECK(ic.va==target && ic.gen==w_code_gen && ic.epoch==w_ic_epoch && ic.fn);
        CHECK(w_thread->depth[0]==before);
    }
    Snapshot state={0};
    w_state_mem(&state);
    u64 epoch=ic.epoch;
    u32 generation=ic.gen;
    u32 old=w_alloc(4);
    CHECK(CALL(VirtualProtect,OTHER,16,PAGE_EXECUTE_READWRITE,old));
    wr32(sp,END_PC); /* VirtualProtect used the scratch call frame. */
    wr8(OTHER+2,4);
    CHECK(generation!=w_code_gen);
    CHECK((u32)w_icall(c,OTHER,37,END_PC,&ic,sp,OBJ,19)==23 && !ic.fn);
    state.load=1; state.at=0;
    w_state_mem(&state);
    CHECK(w_code_gen==generation && w_ic_epoch!=epoch);
    CHECK((u32)w_icall(c,OTHER,37,END_PC,&ic,sp,OBJ,19)==37 && ic.fn && ic.epoch==w_ic_epoch);
    epoch=ic.epoch;
    state.at=0;
    w_state_mem(&state);
    CHECK(ic.gen==w_code_gen && ic.epoch==epoch && ic.epoch!=w_ic_epoch);
    CHECK((u32)w_icall(c,OTHER,37,END_PC,&ic,sp,OBJ,19)==37 && ic.epoch==w_ic_epoch);
    free(state.bytes);
}

/* Wave E. Both dispatch ABIs must see code writes and F6 restoration.
 * Changing the second instruction must resume after the original MOV. */
static void single_body(XbCpu *c,u32 sp)
{
    enum { LEAF=0x101900 };
    WFastIC ic={0};
    init(c,sp,9);
    CHECK(w_callback(LEAF,NULL,0,0)==42 && w_callback(LEAF+16,&sp,1,0)==43);
    CHECK(w_callback(LEAF+32,NULL,0,0)==OBJ && w_callback(LEAF+48,NULL,0,0)==42);
    CHECK(w_callback(0x101a00,NULL,0,0)==c->eax);
    c->eax=LEAF;
    w_invoke(c,0x101220,19);
    CHECK(c->eax==42 && c->esp==sp+4 && w_thread->ret==END_PC);
    init(c,sp,9);
    CHECK((u32)w_icall(c,LEAF,37,END_PC,&ic,sp,OBJ,9)==42 && ic.fn);
    u32 old=w_alloc(4);
    Snapshot state={0};
    w_state_mem(&state);
    CHECK(CALL(VirtualProtect,LEAF,16,PAGE_EXECUTE_READWRITE,old));
    wr32(sp,END_PC);
    CHECK((u32)w_icall(c,LEAF,37,END_PC,&ic,sp,OBJ,9)==42);
    wr8(LEAF+5,0x40); /* INC EAX, RET */
    CHECK((u32)w_icall(c,LEAF,37,END_PC,&ic,sp,OBJ,9)==43 && !ic.fn);
    wr8(LEAF+1,60);
    CHECK(w_callback(LEAF,NULL,0,0)==61);
    state.load=1; state.at=0;
    w_state_mem(&state);
    CHECK((u32)w_icall(c,LEAF,37,END_PC,&ic,sp,OBJ,9)==42 && ic.fn);
    CHECK(w_callback(LEAF,NULL,0,0)==42);
    free(state.bytes);
}

static u64 ticks(void)
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (u64)now.QuadPart;
}

void xb_fn_00101000(XbCpu *c)
{
    XbCpu original=*c;
    u32 sp=c->esp-256;
    leaves(c,sp);
    direct(c,sp);
    cache(c,sp);
    single_body(c,sp);
    init(c,sp,0);
    u64 start=ticks(),sum=0;
    for (u32 i=0;i<500000;++i) {
        c->esp=sp; c->edx=i;
        xb_fn_00101800(c);
        sum+=c->eax;
    }
    u64 elapsed=ticks()-start;
    CHECK(sum==125022750000ull);
    fprintf(stderr,"Wave D parity ticks=%llu sum=%llu\n",elapsed,sum);
    *c=original;
    w_abi(c,0,0);
}
