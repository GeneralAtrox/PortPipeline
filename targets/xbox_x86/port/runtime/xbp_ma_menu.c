/* MK-4D530017, retail US. Entry points are XDK stdcall wrappers, not
 * CXnSock internals. The title still constructs and runs each GoGui form. */
#include "xbp_ma.h"
#include "xbp_hook.h"

typedef struct { u32 fn, nargs; } Export;
static const Export exports[] = {
    {0x16000,0}, {0x238884,1}, {0x238965,0},
    {0x238460,1}, {0x23846b,1}, {0x238476,2}, {0x238481,5},
    {0x238490,1}, {0x23849b,0}, {0x2384a6,2}, {0x2384b1,1},
    {0x2384bc,4}, {0x2384c7,1}, {0x2384d2,8}, {0x2384e1,10},
    {0x238511,3}, {0x23851c,4}, {0x23853a,4}, {0x238558,7},
    {0x238567,3}, {0x238572,4}, {0x23857d,3}, {0x238588,6},
    {0x2385ac,2}, {0x2385b7,2}, {0x2385c2,3}, {0x2385cd,1},
    {0x2385d8,3}, {0x238673,1},
    {0x251222,2}, {0x25122d,2}, {0x251238,2}, {0x251243,1},
    {0x25124e,3}, {0x251287,5}, {0x251296,12}, {0x2512b2,1},
    {0x2512bd,1}, {0x2513e4,3}, {0x2513fb,1}, {0x25160c,1},
    {0x251623,2}, {0x251711,0}, {0x25171e,0},
    {0x2512c8,3}, {0x2512d3,1}, {0x2512de,2}, {0x2512e9,3},
    {0x2512f4,5}, {0x251303,3}, {0x25130e,3}, {0x251319,2},
    {0x251324,3}, {0x25132f,5}, {0x251358,4}, {0x251372,6},
    {0x251381,4}, {0x25139b,6}, {0x2517ae,0}, {0x2517b3,2}
};

static void dispatch(XbCpu *cpu, u32 fn, XbpOrigFn orig, void *ctx)
{
    const Export *e = ctx;
    u32 a[12] = {0};
    (void)orig;
    for (u32 i=0; i<e->nargs; ++i) a[i]=rd32(cpu->esp+4+i*4);
    int sock = (fn>=0x2512c8 && fn<=0x25139b) || fn==0x2517ae || fn==0x2517b3;
    cpu->eax = sock ? ma_socket_call(fn,a) : ma_live_call(fn,a);
    cpu->esp += 4+4*e->nargs;
}

/* Supply the same registry entries the retail resume-from-dashboard path
 * consumes at 92fc0. The native lobby owns startup, logon and teardown. */
static void login(XbCpu *c, u32 fn, XbpOrigFn orig, void *ctx)
{
    (void)fn; (void)ctx;
    u32 tmp = c->esp-0x220;
    if (ma_live_call(0x2384b1,&tmp)) { orig(c); return; }
    XbCpu saved = *c;
    c->esp = tmp;
    u32 store = xbp_guest_call(c,0x22660,0,NULL);
    const u32 fields[][3] = {
        {0x2f06f0,1,4}, {0x2f06e0,0,4}, {0x2f06c8,0,4},
        {0x2f06bc,~0u,4}, {0x2e8668,0,500}
    };
    for (unsigned i=0; i<XB_COUNT(fields); ++i) {
        u32 args[] = {fields[i][0], fields[i][2]==4 ? tmp+504 : tmp, fields[i][2]};
        wr32(tmp+504,fields[i][1]);
        c->ecx = store;
        xbp_guest_call(c,0x22420,3,args);
    }
    *c = saved;
    c->eax = xbp_guest_call(c,0x92f40,0,NULL);
    c->esp += 4;
}

static void lobby(XbCpu *c, u32 fn, XbpOrigFn orig, void *ctx)
{
    (void)fn; (void)ctx;
    u32 menu = c->ecx;
    orig(c);
    u32 form = rd32(menu+0x50);
    u32 root = form ? rd32(form+0x2c) : 0;
    /* The retail update at 93622 maps action 5 to Download. Friends
     * and Stats compare interned menu IDs, independent of language. */
    u32 node = root ? rd32(root+0x1c) : 0;
    for (int n=0; node && n<64; ++n,node=rd32(node+0x18)) {
        u32 id = rd32(node+0x90);
        if (rd32(node+0x68)==5 || (id && (id==rd32(0x384158) ||
                id==rd32(0x384114) || id==rd32(0x38410c))))
            wr32(node+0x70,rd32(node+0x70)&~0x22u);
    }
}

static void slots(XbCpu *c, u32 fn, void *ctx)
{
    (void)fn; (void)ctx;
    u32 slot = rd32(c->esp+4);
    if (slot==4 || slot==5) wr32(c->esp+8,0);
}

void ma_remove(void)
{
    xbp_hook_remove(MA_OWNER);
    ma_stop();
}

int ma_install(void)
{
    if (!ma_init()) return 0;
    for (unsigned i=0; i<XB_COUNT(exports); ++i)
        if (!xbp_hook_add(MA_OWNER,exports[i].fn,NULL,NULL,dispatch,(void *)(exports+i))) goto fail;
    if (!xbp_hook_add(MA_OWNER,0x94180,NULL,NULL,login,NULL) ||
        !xbp_hook_add(MA_OWNER,0x93120,NULL,NULL,lobby,NULL) ||
        !xbp_hook_add(MA_OWNER,0x1c1d50,slots,NULL,NULL,NULL)) goto fail;
    return 1;
fail:
    ma_remove();
    return 0;
}
