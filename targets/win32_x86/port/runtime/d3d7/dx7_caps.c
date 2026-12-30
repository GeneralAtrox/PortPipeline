#include "dx7.h"

const u32 dx_ids[][4]={
    {0x6c14db80,0x11cea733,0x200021a5,0x60e50baf},
    {0xb3a6f3e0,0x11cf2b43,0xaa00dea2,0x5633b900},
    {0x15e65ec0,0x11d23b9c,0x60002fb9,0x5bea9797},
    {0xda044e00,0x11d069b2,0xaa00d5a1,0xbbdfb800},
    {0x0b2b8630,0x11d0ad35,0x6000a68e,0x5bea9797},
    {0x06675a80,0x11d23b9b,0x60002fb9,0x5bea9797},
    {0x6c14db85,0x11cea733,0x200021a5,0x60e50baf},
    {0xf5049e77,0x11d24861,0xa00007a4,0xa82906c9},
    {0xf5049e79,0x11d24861,0xa00007a4,0xa82906c9},
    {0xf5049e7d,0x11d24861,0xa00007a4,0xa82906c9},
    {0x84e63de0,0x11cf46aa,0x00006f81,0x6e1520c0},
    {0xf5049e78,0x11d24861,0xa00007a4,0xa82906c9},
};

/* D3DDEVICEDESC7 has no size prefix. The two D3DPRIMCAPS are 56 bytes each. */
u32 dx_caps(u32 p,int tnl)
{
    u32 caps[59]={0};
    const u32 prim[]={56,0x70,0x160b0,255,0x7ff,0x7ff,255,0x000c500a,5,0x0303033f,0xcf,7,0,0};
    caps[0]=0x8afc1|(tnl ? 0x10000u : 0u);
    memcpy(caps+1,prim,sizeof prim); memcpy(caps+15,prim,sizeof prim);
    caps[29]=0x500; /* DDBD_16 | DDBD_32 */
    caps[30]=0x700; /* Depth also supports DDBD_24. */
    caps[31]=caps[32]=1; caps[33]=caps[34]=4096;
    caps[35]=caps[36]=4096; caps[37]=1;
    caps[44]=2; caps[45]=0xffff; caps[46]=0x20002;
    caps[47]=8; caps[48]=0x501502f9;
    memcpy(caps+49,dx_ids[tnl ? ID_TNL : ID_HAL],16);
    caps[54]=tnl ? 0x1e : 0;
    memcpy(w_ptr(p,sizeof caps,1),caps,sizeof caps);
    return 0;
}

void dx_format(u32 p,const WState_d3d7 *s,int z)
{
    u32 f[]={32,z ? 0x400u : 64u+!!s->mask[3],0,s->bits,0,0,0,0};
    if (s->fourcc) { f[1]=4; f[2]=s->fourcc; f[3]=0; }
    else if (z) f[5]=UINT32_MAX>>(32-s->bits);
    else if (s->mask[0]) memcpy(f+4,s->mask,16);
    else if (s->bits==16) { f[4]=0xf800; f[5]=0x7e0; f[6]=31; }
    else { f[4]=0xff0000; f[5]=0xff00; f[6]=255; }
    memcpy(w_ptr(p,32,1),f,32);
}

u32 dx_formats(u32 callback,u32 context,int z)
{
    static const WState_d3d7 fmt[]={
        {.bits=16},{.bits=32},
        {.bits=16,.mask={0x7c00,0x3e0,31,0x8000}},
        {.bits=16,.mask={0xf00,0xf0,15,0xf000}},
        {.bits=32,.mask={0xff0000,0xff00,255,0xff000000u}}
    };
    static const WState_d3d7 depth[]={{.bits=16},{.bits=24},{.bits=32}};
    if (!w_code_page(callback)) return DX_INVALID;
    u32 args[]={w_alloc(32),context};
    for (int i=0;i<(z ? 3 : 5);++i) {
        dx_format(args[0],(z ? depth : fmt)+i,z);
        if (!w_callback(callback,args,2,0)) break;
    }
    return 0;
}
