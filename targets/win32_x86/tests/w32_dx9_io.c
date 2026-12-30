/* Headless D3D9 + DirectSound8 + DirectInput8 through the PE32 vtables. */
#include "w32_fixture.h"
#include "w32_history.h"
#include "scrub_pick.h"

static u32 data(const void *src,u32 bytes)
{
    u32 p=w_alloc(bytes);
    memcpy(w_ptr(p,bytes,1),src,bytes);
    return p;
}

#define DATA(...) data(ARGS(__VA_ARGS__),sizeof ARGS(__VA_ARGS__))
#define ONE 0x3f800000u
#define DXT1 0x31545844u
#define DXT3 0x33545844u
#define DXT5 0x35545844u

void xb_fn_00101050(XbCpu *c)
{
    u32 info=rd32(c->esp+4),p=rd32(c->esp+8),i=rd32(p);
    CHECK(rd32(info)==rd32(p+4) && rd32(info+36)==19-i);
    CHECK(rd32(info+4)==0x6f1d2b61-i && rd8(info+40)==(u32)(i ? 'M' : 'K'));
    memcpy(w_ptr(p+8+16*i,16,1),w_ptr(info+4,16,0),16);
    wr32(p,i+1);
    w_abi(c,i==0,2);
}

static u32 device(u32 input,u32 guid,u32 size)
{
    u32 p=w_alloc(4);
    CHECK(!METHOD(input,3,guid,p,0));
    u32 obj=rd32(p),n=size==256 ? 256 : size-9,desc=w_alloc(16*n);
    for (u32 i=0;i<n;++i) {
        wr32(desc+16*i+4,size==256 ? i : i<3 ? i*4 : i+9);
        wr32(desc+16*i+8,(i<<8)|(size!=256 && i<3 ? 2 : 12));
    }
    CHECK(!METHOD(obj,11,DATA(24,16,2,size,n,desc)));
    CHECK(!METHOD(obj,13,1,6) && !METHOD(obj,6,1,DATA(20,16,0,0,3)));
    if (size!=256) {
        u32 prop=DATA(20,16,0,0,size==20);
        CHECK(!METHOD(obj,6,2,prop) && !METHOD(obj,5,2,prop) && rd32(prop+16)==(u32)(size==20));
    }
    CHECK(!ZERO(obj,7) && ZERO(obj,25)==1);
    CHECK(METHOD(obj,6,1,DATA(20,16,0,0,9))==0x800700aau);
    return obj;
}

static u32 audio(u32 ds,u32 listener)
{
    u32 p=w_alloc(64),fmt=DATA(0x10001,11025,22050,0x100002,0);
    CHECK(!METHOD(ds,3,DATA(36,0xb0,64,0,fmt,0,0,0,0),p,0));
    u32 b=rd32(p);
    CHECK(!METHOD(b,0,DATA(0x6825a449,0x4d827524,0xe3500f92,0x1eabb36a),p));
    CHECK(rd32(p)==b && ZERO(b,2)==1);
    CHECK(!METHOD(b,0,DATA(0x279afa86,0x11ce4981,0x200021a5,0x60e50baf),p));
    u32 emitter=rd32(p);
    CHECK(!METHOD(emitter,19,ONE,0,ONE,1) && !METHOD(emitter,10,p) && !rd32(p));
    CHECK(!ZERO(listener,17) && !METHOD(emitter,10,p) && rd32(p)==ONE && !ZERO(emitter,2));
    CHECK(!METHOD(b,11,56,24,p,p+4,p+8,p+12,0));
    u32 x=rd32(p),y=rd32(p+8);
    CHECK(x==y+56 && rd32(p+4)==8 && rd32(p+12)==16);
    CHECK(METHOD(b,11,0,4,p,p+4,0,0,0) && METHOD(b,19,x,10,y,14));
    for (u32 i=0;i<12;++i) wr16(i<4 ? x+i*2 : y+(i-4)*2,(u16)(i*1024));
    CHECK(!METHOD(b,19,x,8,y,16));
    CHECK(!METHOD(b,15,(u32)-200) && !METHOD(b,17,12000) && !METHOD(b,8,p) && rd32(p)==12000);
    CHECK(!METHOD(b,5,p,18,0) && rd32(p+4)==11025);
    CHECK(!METHOD(b,13,56) && !METHOD(b,12,0,0,1) && !METHOD(ds,5,b,p));
    u32 copy=rd32(p);
    CHECK(!METHOD(copy,4,p,p+4) && !rd32(p) && !METHOD(copy,9,p) && !rd32(p));
    CHECK(!METHOD(copy,11,0,2,p,p+4,0,0,0) && rd32(p)==y && rd16(y)==4096);
    CHECK(!METHOD(copy,19,y,2,0,0) && !METHOD(copy,17,0) && !METHOD(copy,12,0,0,0));
    w_pack_tick(4);
    CHECK(!METHOD(copy,9,p) && !rd32(p) && !ZERO(copy,2));
    CHECK(!METHOD(b,9,p) && rd32(p)==5 && !ZERO(b,18) && !METHOD(b,4,p,0));
    u32 stopped=rd32(p);
    w_pack_tick(2);
    CHECK(!METHOD(b,4,p,0) && rd32(p)==stopped && !METHOD(b,12,0,0,1));
    CHECK(!METHOD(ds,3,DATA(36,0xc0,64,0,fmt,0,0,0,0),p,0));
    u32 pan=rd32(p);
    CHECK(!METHOD(pan,16,550) && !METHOD(pan,7,p) && rd32(p)==550 && !ZERO(pan,2));
    return b;
}

static u32 texture(u32 d,u32 fmt,u32 rgb)
{
    u32 p=w_alloc(32);
    CHECK(!METHOD(d,23,8,4,0,0,fmt,1,p,0));
    u32 tex=rd32(p),block=fmt==DXT1 ? 8 : 16;
    CHECK(ZERO(tex,13)==4 && METHOD(tex,19,0,p,DATA(1,0,5,4),0));
    u32 end=0;
    for (u32 i=0;i<4;++i) {
        CHECK(!METHOD(tex,19,i,p,0,0));
        u32 q=rd32(p+4),pitch=rd32(p);
        CHECK(pitch==block*(i ? 1 : 2) && (!i || q==end));
        end=q+pitch;
        for (;q<end;q+=block) {
            if (block==16) { wr32(q,UINT32_MAX); wr32(q+4,UINT32_MAX); }
            wr32(q+block-8,rgb); wr32(q+block-4,0);
        }
        CHECK(!METHOD(tex,20,i));
    }
    return tex;
}

static void resources(u32 d)
{
    u32 p=w_alloc(48);
#ifdef W32_TEST_D3DX9
    /* Force the encoder, not the same-format block copy. One transparent
     * texel distinguishes the three alpha layouts in a solid red block. */
    const u32 dxt[]={DXT1,DXT3,DXT5};
    u32 pixels=w_alloc(64);
    for (u32 i=0;i<16;++i) wr32(pixels+i*4,i ? 0xffff0000u : 0x00ff0000u);
    for (u32 i=0;i<3;++i) {
        CHECK(!METHOD(d,23,4,4,1,0,dxt[i],1,p,0));
        u32 tex=rd32(p);
        CHECK(!METHOD(tex,18,0,p));
        u32 surface=rd32(p);
        CHECK(!CALL(D3DXLoadSurfaceFromMemory,surface,0,0,pixels,21,16,0,DATA(0,0,4,4),1,0));
        CHECK(!METHOD(surface,13,p,0,16) && rd32(p)==(i ? 16u : 8u));
        u32 block=rd32(p+4),color=block+(i ? 8 : 0);
        CHECK(rd32(color)==0xf800f800u && rd32(color+4)==(i ? 0u : 3u));
        if (i==1) CHECK(rd32(block)==0xfffffff0u && rd32(block+4)==UINT32_MAX);
        if (i==2) CHECK(rd32(block)==0x100ffu && !rd32(block+4));
        CHECK(!ZERO(surface,14) && !ZERO(surface,2) && !ZERO(tex,2));
    }
    u32 dds=w_alloc(144);
    wr32(dds,0x20534444); wr32(dds+4,124); wr32(dds+12,4); wr32(dds+16,4);
    wr32(dds+28,2); wr32(dds+76,32); wr32(dds+80,4); wr32(dds+84,DXT1);
    wr32(dds+128,0xf800); wr32(dds+136,0x7e0);
    CHECK(!CALL(D3DXCreateTextureFromFileInMemoryEx,d,dds,144,4,4,2,0,DXT1,1,1,1,0,0,0,p));
    u32 compressed=rd32(p);
    CHECK(!METHOD(compressed,19,1,p,0,16) && rd32(p)==8 && rd32(rd32(p+4))==0x7e0);
    CHECK(!METHOD(compressed,20,1) && !METHOD(compressed,18,0,p));
    u32 level=rd32(p);
    CHECK(!CALL(D3DXLoadSurfaceFromMemory,level,0,0,dds+136,DXT1,8,0,DATA(0,0,4,4),1,0));
    CHECK(!METHOD(level,13,p,0,16) && rd32(rd32(p+4))==0x7e0 && !ZERO(level,14));
    CHECK(!ZERO(level,2) && !ZERO(compressed,2));
#endif
    u32 formats[]={21,22,23,25,26,50,51};
    for (u32 i=0;i<7;++i) {
        u32 step=i<2 ? 4 : i==5 ? 1 : 2;
        CHECK(!METHOD(d,23,7,3,0,0,formats[i],1,p,0));
        u32 t=rd32(p);
        CHECK(!METHOD(t,19,0,p,0,0) && rd32(p)==step*7);
        u32 base=rd32(p+4);
        CHECK(!METHOD(t,20,0) && !METHOD(t,19,1,p,0,0) && rd32(p+4)==base+step*21);
        CHECK(rd32(p)==step*3 && !METHOD(t,20,1) && !ZERO(t,2));
    }
    CHECK(!METHOD(d,25,4,0,0,DXT3,1,p,0));
    u32 cube=rd32(p);
    CHECK(!METHOD(cube,18,5,2,p));
    u32 face=rd32(p);
    CHECK(!METHOD(face,13,p,0,0) && rd32(p)==16);
    wr32(rd32(p+4),0xabcdef01);
    CHECK(!ZERO(face,14) && !METHOD(cube,19,5,2,p,0,16) && rd32(rd32(p+4))==0xabcdef01);
    CHECK(!METHOD(cube,20,5,2) && !ZERO(face,2) && !METHOD(d,65,6,cube));
    CHECK(!METHOD(d,24,4,4,4,0,0,51,1,p,0));
    u32 vol=rd32(p);
    CHECK(!METHOD(vol,19,0,p,DATA(1,1,4,4,2,4),0) && rd32(p)==8 && rd32(p+4)==32);
    wr16(rd32(p+8),0xff7f);
    CHECK(!METHOD(vol,20,0) && !METHOD(vol,18,0,p));
    u32 view=rd32(p);
    CHECK(!METHOD(view,9,p,0,16) && rd16(rd32(p+8)+74)==0xff7f);
    CHECK(!ZERO(view,10) && !ZERO(view,2) && !METHOD(d,65,7,vol));
}

static u32 stream(u32 d,u32 slot,const void *bytes,u32 n)
{
    u32 p=w_alloc(8);
    CHECK(!METHOD(d,slot,n*2,0x208,slot==27 ? 101 : 0,0,p,0));
    u32 b=rd32(p);
    CHECK(METHOD(b,11,0,n,p,0x3000));
    for (u32 i=0;i<2;++i) {
        CHECK(!METHOD(b,11,n*i,n,p+4*i,i ? 0x1000 : 0x2000));
        memcpy(w_ptr(rd32(p+4*i),n,1),bytes,n);
        CHECK(!ZERO(b,12));
    }
    CHECK(!memcmp(w_ptr(rd32(p),2*n,0),bytes,n) && rd32(p+4)==rd32(p)+n);
    return b;
}

static void blocks(u32 d,u32 a,u32 b)
{
    u32 p=w_alloc(64);
    CHECK(!METHOD(d,65,0,a) && !METHOD(d,59,1,p));
    u32 all=rd32(p);
    CHECK(!METHOD(d,65,0,b) && !ZERO(all,4) && !METHOD(d,65,0,a));
    CHECK(!ZERO(all,5) && !METHOD(d,64,0,p) && rd32(p)==b);
    ZERO(b,2);
    CHECK(!ZERO(all,2) && !ZERO(d,60) && ZERO(d,60));
    CHECK(!METHOD(d,65,0,a) && !METHOD(d,57,174,1) && !METHOD(d,75,DATA(0,0,32,64)));
    CHECK(!METHOD(d,55,0,DATA(ONE,0,0,0)) && !METHOD(d,61,p));
    u32 mask=rd32(p);
    CHECK(!METHOD(d,58,174,p) && !rd32(p));
    CHECK(!METHOD(d,57,60,0xabcdef01) && !ZERO(mask,5));
    CHECK(!METHOD(d,58,60,p) && rd32(p)==0xabcdef01);
    CHECK(!METHOD(d,56,0,p) && rd32(p)==ONE && !METHOD(d,76,p) && rd32(p+8)==32);
    CHECK(!METHOD(d,64,0,p) && rd32(p)==a);
    ZERO(a,2);
    CHECK(!ZERO(mask,2) && !METHOD(d,70,p) && rd32(p)==1);
}

static void scene(u32 d,u32 back,u32 rt,u32 depth,u32 a,u32 b)
{
    u32 p=w_alloc(64);
    float quad[][6]={{-1,-1,.5f,1,0,0},{64,-1,.5f,1,1,0},{-1,64,.5f,1,0,1},{64,64,.5f,1,1,1}};
    u16 index[]={0,1,2,2,1,3};
    u32 vb=stream(d,26,quad,sizeof quad),ib=stream(d,27,index,sizeof index);
    CHECK(!METHOD(d,100,0,vb,0,24) && !METHOD(d,104,ib) && !METHOD(d,89,0x104));
    CHECK(!METHOD(d,37,0,rt) && !METHOD(d,39,depth) && !METHOD(d,38,0,p) && rd32(p)==rt);
    ZERO(rt,2);
    CHECK(!METHOD(d,57,174,0) && !METHOD(d,57,22,1) && !METHOD(d,57,7,1));
    CHECK(!METHOD(d,67,0,1,2) && !METHOD(d,67,0,2,2) && !METHOD(d,67,1,1,1));
    blocks(d,a,b);
    CHECK(!METHOD(d,118,9,p) && !METHOD(d,118,8,p+4));
    u32 occ=rd32(p),event=rd32(p+4);
    CHECK(ZERO(occ,4)==9 && ZERO(event,5)==4 && METHOD(event,6,2));
    CHECK(!ZERO(d,41) && !METHOD(d,43,0,0,7,0,ONE,0));
    CHECK(!METHOD(occ,6,2) && METHOD(occ,7,p,4,0)==1);
    CHECK(!METHOD(d,82,4,0,0,4,0,2));
    CHECK(!METHOD(occ,6,1) && !METHOD(occ,7,p,4,1) && rd32(p)==2048);
    CHECK(!METHOD(d,75,DATA(32,0,64,64)) && !METHOD(d,65,0,b));
    CHECK(!METHOD(d,82,4,4,0,4,6,2));
    CHECK(!METHOD(d,57,174,0) && !METHOD(d,57,23,2));
    CHECK(!METHOD(occ,6,2) && !METHOD(d,84,4,0,4,2,data(index,sizeof index),101,data(quad,sizeof quad),24));
    CHECK(!METHOD(occ,6,1) && !METHOD(occ,7,p,4,1) && !rd32(p));
    CHECK(!METHOD(d,105,p) && !rd32(p) && !METHOD(d,101,0,p,p+4,p+8) && !rd32(p));
    CHECK(!ZERO(vb,2) && !ZERO(ib,2));
    /* With depth disabled the recorded world-space plane alone rejects this triangle. */
    float left[]={-.9f,-.9f,.25f, -.5f,.9f,.25f, -.1f,-.9f,.25f};
    CHECK(!METHOD(d,57,7,0) && !METHOD(d,57,152,1) && !METHOD(d,89,2));
    CHECK(!METHOD(occ,6,2) && !METHOD(d,83,4,1,data(left,sizeof left),12));
    CHECK(!METHOD(occ,6,1) && !METHOD(occ,7,p,4,1) && !rd32(p) && !METHOD(d,57,152,0));
    CHECK(!METHOD(d,57,23,4) && !ZERO(d,42) && !METHOD(event,6,1));
    CHECK(METHOD(event,7,0,0,0)<=1 && !METHOD(event,7,p,4,1) && rd32(p)==1);
    CHECK(!ZERO(occ,2) && !ZERO(event,2));
    CHECK(!METHOD(d,39,0) && !METHOD(d,37,0,back) && !METHOD(d,34,rt,0,back,0,1));
}

/* SHORT2, SHORT4 and UBYTE4 reach a vertex shader as exact floats. Each
 * triangle adds a bias that leaves .4 per channel only for exact values. */
static void integers(u32 d)
{
    static const u32 packed[][3]={{6,0x00038000,0},{7,0x7fff8000,0x0005ffff},{5,0x030201c8,0}};
    static const float bias[][4]={{32768.4f,-2.6f,.4f,0},{32768.4f,-32766.6f,1.4f,-4},{-199.6f,-.6f,-1.6f,-2}};
    u32 out=w_alloc(8);
    CHECK(!METHOD(d,91,DATA(0xfffe0101,31,0x80000000,0x900f0000,31,0x80000002,0x900f0001,
        1,0xc00f0000,0x90e40000,4,0xd00f0000,0x90e40001,0xa0e40000,0xa0e40001,65535),out));
    u32 vs=rd32(out);
    if (!w_replaying) g_scrub_arm_next=1;
    CHECK(!ZERO(d,41) && !METHOD(d,43,0,0,3,0,ONE,0) && !METHOD(d,58,22,out));
    u32 cull=rd32(out);
    CHECK(!METHOD(d,57,22,1) && !METHOD(d,67,0,1,2) && !METHOD(d,67,0,2,0) && !METHOD(d,67,1,1,1));
    for (u32 i=0;i<3;++i) {
        struct { float p[3]; u32 v[2]; } tri[3];
        for (u32 k=0;k<3;++k) {
            tri[k].p[0]=-.8f+.5f*i+.3f*k; tri[k].p[1]=k==1 ? 1.f : -1.f; tri[k].p[2]=.5f;
            memcpy(tri[k].v,packed[i]+1,8);
        }
        CHECK(!METHOD(d,26,sizeof tri,0,0,0,out,0)); u32 vb=rd32(out);
        CHECK(!METHOD(vb,11,0,sizeof tri,out,0));
        memcpy(w_ptr(rd32(out),sizeof tri,1),tri,sizeof tri);
        CHECK(!ZERO(vb,12) && !METHOD(d,86,DATA(0,2,12<<16,packed[i][0]|2<<16,255,17),out));
        u32 decl=rd32(out);
        CHECK(!METHOD(d,87,decl) && !METHOD(d,92,vs) && !METHOD(d,100,0,vb,0,20));
        CHECK(!METHOD(d,94,0,DATA(ONE,ONE,ONE,ONE),1) && !METHOD(d,94,1,data(bias[i],16),1));
        CHECK(!METHOD(d,81,4,0,1) && !METHOD(d,100,0,0,0,0) && !METHOD(d,89,0x304));
        ZERO(vb,2); ZERO(decl,2);
    }
    CHECK(!METHOD(d,92,0) && !METHOD(d,57,22,cull) && !ZERO(d,42) && !METHOD(d,17,0,0,0,0));
    ZERO(vs,2);
    for (u32 i=0;i<3;++i) {
        u32 x=160+160*i,got=w_display.pixels[240*640+x];
        fprintf(stderr,"integer %u=%08x\n",i,got);
        CHECK(got==0x666666);
        ScrubHitStack hit;
        if (!w_replaying) CHECK(scrub_pick_probe((int)x,240,&hit) && hit.count && hit.layer[0].draw_id==i+1);
    }
    if (!w_replaying) scrub_pick_close();
}

void dx9_io(u32 d,u32 back,u32 ds,u32 listener,u32 narrow,u32 wide)
{
    integers(d);
    u32 p=w_alloc(512);
    for (u32 j=0;j<2;++j) {
        wr32(p,0); wr32(p+4,j ? 1100 : 580);
        CHECK(!METHOD(j ? wide : narrow,4,0,0x101050,p,1) && rd32(p)==2);
    }
    CHECK(METHOD(narrow,3,DATA(0x6f1d2b60,0,0,0),p,0)==0x80070002u);
    u32 key=device(wide,p+8,256),mouse=device(narrow,p+24,20),absolute=device(wide,p+24,16);
    CHECK(!METHOD(d,28,64,64,21,0,0,1,p,0) && !METHOD(d,29,64,64,75,0,0,0,p+4,0));
    u32 rt=rd32(p),depth=rd32(p+4),red=texture(d,DXT1,0xf800),green=texture(d,DXT5,0x7e0);
    resources(d);
    /* Align the virtual poll clock after the optional D3DX fixture. */
    u32 ms=w_ms;
    while (ms==w_ms || w_ms%20) CHECK(ZERO(d,3)==0);
    u32 b=audio(ds,listener);
    u32 last=0;
    for (u32 i=0;i<2;++i) {
        int replay=w_replaying;
        if (!replay) g_scrub_arm_next=1;
        w_pack_event(0,30,i ? 0 : 128);
        w_pack_event(1,0,7); w_pack_event(1,4,4); w_pack_event(1,8,120); w_pack_event(1,19,128);
        CHECK(!METHOD(key,9,256,p) && rd8(p+30)==(i ? 0u : 128u));
        if (i) {
            /* The key-down event was queued across the rewind anchor. */
            wr32(p+100,UINT32_MAX);
            CHECK(!METHOD(key,10,20,p,p+100,0) && rd32(p+100)==2);
            CHECK(rd32(p)==30 && rd32(p+4)==128 && rd32(p+20)==30 && !rd32(p+24));
            CHECK(rd32(p+12)+5==rd32(p+32) && rd32(p+32)==last+1);
        }
        CHECK(!METHOD(mouse,9,20,p) && rd32(p)==7 && rd32(p+8)==120 && rd8(p+19)==128);
        CHECK(!METHOD(mouse,9,20,p) && !rd32(p) && !rd32(p+8));
        CHECK(!METHOD(absolute,9,16,p) && rd32(p)==19+7*(i+1));
        wr32(p+100,UINT32_MAX);
        CHECK(METHOD(mouse,10,20,p,p+100,1)==1 && rd32(p+100)==3);
        CHECK(rd32(p)==4 && rd32(p+20)==8 && rd32(p+40)==19 && !rd32(p+56));
        CHECK(rd32(p+12)+2==rd32(p+52) && (!last || rd32(p+52)==last+5));
        last=rd32(p+52);
        CHECK(METHOD(mouse,10,20,p,p+100,0)==1 && !METHOD(mouse,10,20,p,p+100,0) && !rd32(p+100));
        scene(d,back,rt,depth,i ? green : red,i ? red : green);
        w_pack_tick(11);
        CHECK(!METHOD(b,4,p,p+4) && rd32(p)<64 && rd32(p+4)<64 && w_nonzero_samples);
        fprintf(stderr,"io phase=%u seq=%u cursor=%u pcm=%08x\n",i,last,rd32(p),w_pcm_hash);
        CHECK(!METHOD(d,17,0,0,0,0));
        for (u32 j=0;j<2;++j) {
            u32 x=160+320*j;
            CHECK(w_display.pixels[240*640+x]==((i^j) ? 0xff00u : 0xff0000u));
            if (!replay) {
                ScrubHitStack hit;
                CHECK(scrub_pick_probe((int)x,240,&hit) && hit.count && hit.layer[0].draw_id==j+1);
                CHECK(scrub_pick_draw_info(j+1)->pixel_count==640*240);
            }
        }
        if (!replay) { fprintf(stderr,"stretch picks=1,2\n"); scrub_pick_close(); }
    }
    CHECK(!ZERO(mouse,8) && ZERO(mouse,25)==0x8007000cu && !ZERO(mouse,7));
    CHECK(!ZERO(b,18) && !ZERO(b,2));
}
