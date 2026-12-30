#include "d3d9/dx9.h"
#include "dxmath.h"
#include <math.h>


/* The helper interfaces use the same guest device and submit ordinary
 * draws. Save all bindings around a helper submission. No host HDC,
 * device or mesh pointer crosses the ABI. */

void x_object_drop(WObject *o)
{
    if (o->type==X_MESH) {
        w_release(n_obj(o->flags));
        w_release(n_obj(o->bytes));
    } else x_text_drop(o);
    if (o->data) w_heap(A_GlobalFree,&o->data);
}

static u32 sphere(const u32 *a)
{
    float radius; memcpy(&radius,a+1,4);
    u32 slices=a[2],stacks=a[3];
    if (slices<3 || stacks<2 || slices>512 || stacks>512 || !(radius>0) || !a[4]) return BAD;
    if (a[5]) return UNSUP;
    u32 count=(stacks-1)*slices+2,faces=(stacks-1)*slices*2;
    if (count>65535) return UNSUP;
    u32 out=w_thread->cpu.esp-16;
    u32 args[]={a[0],count*24,0,18,1,out,0};
    u32 hr=n_create(26,args);
    if (hr) return hr;
    WObject *vb=n_obj(rd32(out));
    args[1]=faces*6; args[3]=101;
    hr=n_create(27,args);
    if (hr) { w_release(vb); return hr; }
    WObject *ib=n_obj(rd32(out));
    float *vertices=(float *)w_ptr(vb->data,vb->bytes,1);
    for (u32 i=0;i<count;++i) {
        u32 ring=!i ? 0 : i==count-1 ? stacks : 1+(i-1)/slices;
        float phi=3.14159265f*(float)ring/(float)stacks;
        float theta=6.2831853f*(float)(i ? (i-1)%slices : 0)/(float)slices;
        float n[]={sinf(phi)*cosf(theta),sinf(phi)*sinf(theta),cosf(phi)};
        for (u32 k=0;k<3;++k) { vertices[i*6+k]=radius*n[k]; vertices[i*6+3+k]=n[k]; }
    }
    u16 *idx=(u16 *)w_ptr(ib->data,ib->bytes,1);
    for (u32 j=0;j<stacks;++j) for (u32 i=0;i<slices;++i) {
        u32 next=(i+1)%slices,base=1+j*slices;
        u32 tl=j ? base+i-slices : 0,tr=j ? base+next-slices : 0;
        u32 bl=j==stacks-1 ? count-1 : base+i,br=j==stacks-1 ? count-1 : base+next;
        if (j) { *idx++=(u16)tl; *idx++=(u16)bl; *idx++=(u16)tr; }
        if (j<stacks-1) { *idx++=(u16)tr; *idx++=(u16)bl; *idx++=(u16)br; }
    }
    WObject *o=w_create(X_MESH,a[4]);
    o->flags=vb->va; o->bytes=ib->va;
    return 0;
}

static u32 mesh(WObject *o,u32 slot,const u32 *a)
{
    WObject *vb=n_obj(o->flags),*ib=n_obj(o->bytes);
    switch (slot) {
    case 3: {
        if (a[1] || !nine.scene) return BAD;
        Device9 saved=nine;
        nine.streams[0]=(Stream9){vb->va,0,24,1}; nine.ib=ib->va; nine.fvf=18; nine.decl=0;
        u32 args[]={nine.device,4,0,0,vb->bytes/24,0,ib->bytes/6};
        u32 result=n_draw(82,args);
        nine=saved;
        return result;
    }
    case 4: return ib->bytes/6;
    case 5: return vb->bytes/24;
    case 6: return 18;
    case 8: return 24;
    case 9: return 0x220;
    case 10: return n_get(nine.device,a[1]);
    case 13: case 14: return n_get(slot==13 ? vb->va : ib->va,a[1]);
    case 15: case 17: {
        u32 args[]={0,0,0,a[2],a[1]};
        return n_resource(slot==15 ? vb : ib,11,args);
    }
    case 16: case 18: return n_resource(slot==16 ? vb : ib,12,a);
    default: return UNSUP;
    }
}

u32 x_method(WObject *o,u32 slot,const u32 *a)
{
    if (!slot) return w_query(o,a,0);
    if (o->type==X_MESH) return mesh(o,slot,a);
    if (slot==3) return n_get(nine.device,a[1]);
    return o->type==X_SPRITE ? x_sprite(o,slot,a) : x_font(o,slot,a);
}

u32 x_create(WApi api,const u32 *a)
{
    if (a[0]!=nine.device || !a[0]) return BAD;
    if (api==A_D3DXCreateSphere) return sphere(a);
    if (api==A_D3DXCreateFontA) {
        u32 hr=n_allocate(X_FONT,X_FONT_BYTES,a[11]);
        if (hr) return hr;
        u32 p=w_object(rd32(a[11]),X_FONT)->data;
        memcpy(w_ptr(p,20,1),a+1,20);
        for (u32 i=0;i<4;++i) wr8(p+20+i,(u8)a[6+i]);
        if (a[10]) strncpy_s((char *)w_ptr(p+24,32,1),32,w_str(a[10]),_TRUNCATE);
        return 0;
    }
    u32 hr=n_allocate(X_SPRITE,X_SPRITE_BYTES,a[1]);
    if (!hr) {
        u32 p=w_object(rd32(a[1]),X_SPRITE)->data;
        for (u32 j=0;j<4;++j) wr32(p+20*j,0x3f800000);
    }
    return hr;
}
