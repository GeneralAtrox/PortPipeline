#include "dx7.h"

DXContext dx={.bpp=32};

/* Large buffers live outside the guest's heap, as video memory does. */
u32 dx_alloc(u32 n)
{
    u32 a[]={64,n},v[]={0,n,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE};
    return n<65536 ? w_heap(A_GlobalAlloc,a) : w_virtual(A_VirtualAlloc,v);
}

void dx_free(u32 addr)
{
    u32 a[]={addr,0,MEM_RELEASE};
    if (addr>=0x30000000u) w_virtual(A_VirtualFree,a);
    else if (addr) w_heap(A_GlobalFree,a);
}

void dx_ref(u32 *field,u32 type,u32 va)
{
    if (*field==va) return;
    if (va) ++w_object(va,type)->refs;
    if (*field) w_release(w_object(*field,type));
    *field=va;
}

u32 w_dx7(WApi api,const u32 *a)
{
    if (api==A_DirectDrawEnumerateExA) {
        if (!a[0]) return DX_INVALID;
        u32 params[]={0,w_string("Primary Display Driver"),w_string("display"),a[1],1};
        w_callback(a[0],params,5,0);
        return 0;
    }
    int ex=api==A_DirectDrawCreateEx;
    if (!a[1] || a[2+ex]) return DX_INVALID;
    if (ex && !w_guid(a[2],dx_ids[ID_DD7])) return DX_NO;
    w_create(ex ? DX_DD7 : DX_DD1,a[1]);
    return 0;
}

static u32 modes(const u32 *a)
{
    static const u32 sizes[][2]={{640,480},{800,600},{1024,768},{1280,960},{1280,720},{1920,1080}};
    u32 filter=a[2],p=w_alloc(124),args[]={p,a[3]};
    if (!a[4]) return DX_INVALID;
    for (u32 i=0;i<sizeof sizes/sizeof sizes[0];++i) for (u32 b=16;b<=32;b+=16) {
        u32 w=sizes[i][0],h=sizes[i][1],flags=filter ? rd32(filter+4) : 0;
        if (((flags&4) && w!=rd32(filter+12)) || ((flags&2) && h!=rd32(filter+8)) ||
            ((flags&4096) && b!=rd32(filter+84))) continue;
        memset(w_ptr(p,124,1),0,124);
        wr32(p,124); wr32(p+4,0x4100e); wr32(p+8,h); wr32(p+12,w); wr32(p+16,w*(b/8)); wr32(p+24,60);
        dx_format(p+72,&(WState_d3d7){.bits=b},0);
        if (!w_callback(a[4],args,2,0)) return 0;
    }
    return 0;
}

static u32 adapter(WObject *o,u32 slot,const u32 *a)
{
    switch (slot) {
    case 0: {
        if (!a[2]) return DX_INVALID;
        u32 type=w_guid(a[1],dx_ids[ID_D3D]) ? DX_D3D : w_guid(a[1],dx_ids[ID_DD7]) ? DX_DD7 :
            w_guid(a[1],dx_ids[ID_DD2]) ? DX_DD2 : w_guid(a[1],dx_ids[ID_DD]) ? DX_DD1 : 0;
        if (!type || type==o->type) return w_query(o,a,type!=0);
        w_create(type,a[2]); return 0;
    }
    case 4:
        if (!a[2] || a[3]) return DX_INVALID;
        w_create(DX_CLIP,a[2]); return 0;
    case 6: return dx_create_surface(a);
    case 8: return modes(a);
    case 11:
        for (int i=1;i<=2;++i) if (a[i]) {
            u32 p=a[i],size=rd32(p);
            if (size<140 || size>380) return DX_INVALID;
            memset(w_ptr(p+4,size-4,1),0,size-4);
            wr32(p+4,0x04000241); wr32(p+8,0x00080000);
            wr32(p+56,0x700); wr32(p+60,128u<<20); wr32(p+64,dx_video_free());
            wr32(p+132,0x004a7a18);
            if (size==380) wr32(p+364,0x004a7a18);
        }
        return 0;
    case 19: w_width=640; w_height=480; dx.bpp=32; return 0;
    case 20: o->flags=a[2]; return 0;
    case 21:
        if (!a[1] || !a[2] || a[1]>4096 || a[2]>4096 || (a[3]!=16 && a[3]!=32)) return DX_INVALID;
        w_width=a[1]; w_height=a[2]; dx.bpp=a[3]; return 0;
    case 22: w_advance(16-w_ms%16); return 0;
    case 23:
        if (!w_span(a[1],4,0) || (!a[2] && !a[3]) ||
            (a[2] && !w_span(a[2],4,1)) || (a[3] && !w_span(a[3],4,1))) return DX_INVALID;
        if (a[2]) wr32(a[2],128u<<20);
        if (a[3]) wr32(a[3],dx_video_free());
        return 0;
    case 25:
        for (u32 i=0;i<w_object_count;++i)
            if (w_objects[i].type==DX_SURFACE) w_objects[i].d3d7.lost=0;
        return 0;
    case 27:
        if (!w_span(a[1],1068,1)) return DX_INVALID;
        w_identify(a[1]); return 0;
    default: return DX_INVALID;
    }
}

static u32 clipper(WObject *o,u32 slot,const u32 *a)
{
    if (!slot) return w_query(o,a,w_guid(a[1],dx_ids[ID_CLIP]));
    o->data=a[2]; return 0;
}

static u32 factory(WObject *o,u32 slot,const u32 *a)
{
    switch (slot) {
    case 0: return w_query(o,a,w_guid(a[1],dx_ids[ID_D3D]));
    case 3:
        if (!a[1]) return DX_INVALID;
        for (int tnl=0;tnl<=1;++tnl) {
            u32 p=w_alloc(236),name=w_string(tnl ? "TnL HAL" : "HAL");
            u32 args[]={w_string("Direct3D 7"),name,p,a[2]};
            dx_caps(p,tnl);
            if (!w_callback(a[1],args,4,0)) break;
        }
        return 0;
    case 4: {
        int tnl=w_guid(a[1],dx_ids[ID_TNL]);
        if (!a[3] || dx.device || (!tnl && !w_guid(a[1],dx_ids[ID_HAL]))) return DX_INVALID;
        WObject *s=w_object(a[2],DX_SURFACE);
        if (s->flags&DX_Z) return DX_INVALID;
        WObject *dev=w_create(DX_DEVICE,a[3]);
        dev->flags=(u32)tnl;
        dx.device=dev->va;
        dx_ref(&dx.target,DX_SURFACE,s->va);
        dx.depth=s->d3d7.z ? w_object(s->d3d7.z,DX_SURFACE)->d3d7.bits : 32;
        dx_dirty=FF_ALL;
        ff_defaults(&dx.ff,s->d3d7.width,s->d3d7.height);
        return 0;
    }
    case 5: return dx_create_vb(a);
    case 6: return dx_formats(a[2],a[3],1);
    case 7:
        for (u32 i=0;i<w_object_count;++i) ff_release(dx_cache+i);
        return 0;
    default: return DX_INVALID;
    }
}

static void focus(u32 on)
{
    if (on) return;
    for (u32 i=0;i<w_object_count;++i) {
        WObject *o=w_objects+i;
        if (o->type==DX_SURFACE && o->refs && !(o->flags&0x800) && !(o->d3d7.caps2&0x18))
            o->d3d7.lost=1;
    }
}

static void close_dx(void)
{
    for (u32 i=0;i<W_OBJECTS;++i) ff_release(dx_cache+i);
    dx_dirty=FF_ALL;
    dx_surface_close();
    ff_frame_close();
}

static void state(Snapshot *s)
{
    SAVE(dx);
    if (s->load) close_dx();
}

static void drop_vb(WObject *o) { dx_free(o->data); }

#define ADAPTER(n,mem) 3,1,1,[4]=4,[6]=4,[8]=5,[11]=3,[19]=1,3,n,3,mem,[25]=1
static const WClass classes[]={
    {DX_DD1,adapter,NULL,{ADAPTER(4,0)}},
    {DX_DD2,adapter,NULL,{ADAPTER(6,4)}},
    {DX_DD7,adapter,NULL,{ADAPTER(6,4),[27]=3}},
    {DX_CLIP,clipper,NULL,{3,1,1,[8]=3}},
    {DX_SURFACE,dx_surface,dx_drop_surface,{3,1,1,2,[5]=6,[11]=3,3,[14]=2,[21]=2,2,[24]=1,5,[27]=1,2,3,[32]=2}},
    {DX_D3D,factory,NULL,{3,1,1,3,4,4,4,1}},
    {DX_DEVICE,dx_device,dx_drop_device,{3,1,1,2,3,1,1,[10]=7,3,3,2,3,2,2,2,3,3,3,3,1,2,
        [25]=6,8,2,2,[31]=6,8,[34]=3,3,4,4,2,2,2,2,[44]=3,3}},
    {DX_BLOCK,NULL,dx_drop_block,{0}},
    {DX_VB,dx_vb,drop_vb,{3,1,1,4,1,8,2,3}},
    {0}
};

const WPack w_pack_d3d7={.classes=classes,.state=state,.focus=focus,.close=close_dx};
