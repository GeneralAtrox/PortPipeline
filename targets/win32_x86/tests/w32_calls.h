/* Guest ABI calls shared by synthetic runners. */
static const u32 counts[]={
#define API(d,n,c,g) c,
#include "w32_api.inc"
#undef API
};

static u32 invoke(u32 target,const u32 *args,u32 n,int slot)
{
    XbCpu *c=&w_thread->cpu;
    u32 sp=c->esp;
    for (u32 i=n;i;--i) { c->esp-=4; wr32(c->esp,args[i-1]); }
    c->esp-=4;
    wr32(c->esp,W_END);
    if (slot) xb_import(c,target,17);
    else xb_calli(c,target,19);
    if (target==(0x90000000u|A_wsprintfA)) c->esp+=4*n;
    CHECK(c->esp==sp);
    return c->eax;
}

u32 test_call(WApi api,const u32 *args)
{
    return invoke(0x90000000u|api,args,counts[api],0);
}

u32 test_method(u32 obj,u32 slot,const u32 *args,u32 n)
{
    return invoke(rd32(rd32(obj)+4*slot),args,n,0);
}
