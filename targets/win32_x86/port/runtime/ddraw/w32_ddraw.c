#include "w32_packs.h"

u32 w_create_ddraw(WApi api,const u32 *a)
{
    if (api==A_DirectXSetupGetVersion) {
        if (!w_has_d3d7) return 0;
        if ((a[0] && !w_span(a[0],4,1)) || (a[1] && !w_span(a[1],4,1))) return 0;
        if (a[0]) wr32(a[0],0x00040007);
        if (a[1]) wr32(a[1],0);
        return 1;
    }
    if (api==A_DirectDrawEnumerateA) {
        if (!w_code_page(a[0])) return 0x80070057u;
        u32 args[]={0,w_string("Primary Display Driver"),w_string("display"),a[1]};
        w_callback(a[0],args,4,0); return 0;
    }
    if (w_has_d3d7) return w_dx7(api,a);
    (void)api;
    if (!a[1] || a[2]) return 0x80070057u;
    w_create(W_DD,a[1]);
    return 0;
}

static void drop_surface(WObject *o)
{
    if (o->ddraw.dc) w_surface_dc(o,0);
    if (o->ddraw.back) {
        WObject *back=w_object(o->ddraw.back,W_SURFACE);
        back->owned=0;
        w_release(back);
    }
    if (o->ddraw.palette) w_release(w_object(o->ddraw.palette,W_PALETTE));
}

static void focus(u32 on)
{
    if (on) return;
    for (u32 i=0;i<w_object_count;++i) {
        WObject *s=w_objects+i;
        if (s->refs && s->type==W_SURFACE && (s->flags&(16|512|0x4000))) s->ddraw.lost=1;
    }
}

static void draw(WObject *o,int flip)
{
    if (!(o->flags&512) || !o->ddraw.palette || o->locked || o->ddraw.dc || o->ddraw.lost) return;
    WObject *palette=w_object(o->ddraw.palette,W_PALETTE);
    u8 *p=w_ptr(palette->data,1024,0), *indices=w_ptr(o->data,o->bytes,0);
    if (flip && o->ddraw.pitch==o->ddraw.width)
        w_present_dib(o->data,o->ddraw.width,o->ddraw.height,indices,p);
    else w_present_indexed(o->data,o->ddraw.width,o->ddraw.height,o->ddraw.pitch,indices,p);
}

void w_draw(WObject *o) { draw(o,0); }
void w_flip_draw(WObject *o) { draw(o,1); }

u32 w_ddraw(WObject *o,u32 slot,const u32 *a)
{
    const u32 invalid=0x80070057u;
    switch (slot) {
    case 5: {
        if (!a[3] || a[4] || !(a[1]&4)) return invalid;
        WObject *p=w_create(W_PALETTE,a[3]);
        p->flags=a[1]; p->data=w_alloc(1024);
        if (a[2]) memcpy(w_ptr(p->data,1024,1),w_ptr(a[2],1024,0),1024);
        return 0;
    }
    case 6: {
        u32 desc=a[1];
        if (!desc || !a[2] || a[3] || rd32(desc)!=108) return invalid;
        u32 caps=rd32(desc+104),primary=caps&512;
        u32 width=primary ? w_width : rd32(desc+12),height=primary ? w_height : rd32(desc+8);
        if (!width || width>4096 || !height || height>4096) return invalid;
        u32 chain=primary && (caps&16);
        if (chain && rd32(desc+20)!=1) return invalid;
        WObject *s=w_create(W_SURFACE,a[2]);
        s->flags=caps; s->ddraw.width=width; s->ddraw.height=height;
        s->ddraw.pitch=(width+3)&~3u; s->bytes=s->ddraw.pitch*height;
        s->data=w_alloc(s->bytes);
        if (chain) {
            u32 out=w_alloc(4);
            WObject *back=w_create(W_SURFACE,out);
            back->ddraw=s->ddraw; back->owned=1;
            back->flags=(caps&~(512u|32u))|4;
            back->bytes=s->bytes; back->data=w_alloc(back->bytes);
            s->flags|=32; s->ddraw.back=back->va;
        }
        return 0;
    }
    case 19: w_width=640; w_height=480; return 0;
    case 20: o->flags=a[2]; return 0;
    case 21:
        if (!a[1] || !a[2] || a[1]>4096 || a[2]>4096 || a[3]!=8) return invalid;
        w_width=a[1]; w_height=a[2]; return 0;
    default: w_fail("DirectDraw slot",slot);
    }
}

static const WClass classes[]={
    {W_DIAG,w_diagnose,NULL,{3,1,1,2,2}},
    {W_CONTAINER,w_diagnose,NULL,{3,1,1,2,4,3,2,4,3}},
    {W_DETECT,w_detect_method,NULL,{3,1,1,[11]=3,[12]=2,[18]=2,[20]=3,[23]=4,[26]=1,[27]=3}},
    {W_DD,w_ddraw,NULL,{0,1,1,0,0,5,4,0,0,0,0,0,0,0,0,0,0,0,0,1,3,4}},
    {W_SURFACE,w_surface,drop_surface,{0,1,1,0,0,6,0,6,0,0,0,3,3,2,2,0,3,2,2,0,2,2,2,0,1,5,2,1,0,3,0,2,2}},
    {W_PALETTE,w_palette,NULL,{0,1,1,0,5,0,5}},
    {0}
};

static u32 ordinal(u32 module,u32 number)
{
    return module==w_module("dsetup") && number==11 ? 0x90000000u|A_DirectXSetupGetVersion : 0;
}

const WPack w_pack_ddraw={
    .ordinal=ordinal,
    .classes=classes,.focus=focus,.activate=w_provider
};
