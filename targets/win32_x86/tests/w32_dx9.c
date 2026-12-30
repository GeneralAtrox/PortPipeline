#include "w32_fixture.h"
#include "w32_calls.h"
#include "w32_history.h"
#include "scrub_pick.h"

void slots0(void);
void dx9_render(u32 d,u32 back);
void dx9_clamp(u32 device);
void dx9_resident(u32 d,u32 back);
void dx9_io(u32 d,u32 back,u32 ds,u32 listener,u32 narrow,u32 wide);

static u32 copy(const void *bytes,u32 n)
{
    u32 p=w_alloc(n);
    memcpy(w_ptr(p,n,1),bytes,n);
    return p;
}

#define DATA(...) copy(ARGS(__VA_ARGS__),sizeof ARGS(__VA_ARGS__))

static u32 block(XbCpu *c)
{
    return rd32(rd32(c->fs_base+44)+4*rd32(0x105080));
}

void xb_fn_00101010(XbCpu *c)
{
    u32 why=rd32(c->esp+8),p=block(c);
    CHECK(rd32(c->esp+4)==0x100000 && rd32(p)==42 && !rd32(p+8));
    if (why==1 || why==2) { CHECK(rd32(p+4)==23); wr32(p+4,why); }
    if (why==3) CHECK(rd32(p+4)==9);
    if (!why) { CHECK(rd32(p+4)==1); fprintf(stderr,"TLS detach\n"); }
    w_abi(c,0,3);
}

void xb_fn_00101020(XbCpu *c)
{
    CHECK(rd32(block(c)+4)==2); wr32(block(c)+4,9);
    w_abi(c,0,1);
}

void xb_fn_00101000(XbCpu *c)
{
    slots0();
    CHECK(rd32(block(c)+4)==1 && !rd32(0x1050e0));
    CHECK(invoke(0x105004,NULL,0,1)==1 && rd32(0x1050e0)==w_module("kernel32"));
    CHECK(invoke(0x105004,NULL,0,1)==1);
    u32 thread=CALL(CreateThread,0,0,0x101020,0,4,0);
    CHECK(thread && CALL(ResumeThread,thread)==1 && !CALL(WaitForSingleObject,thread,100));
    CHECK(rd32(block(c)+4)==1);
    u32 out=w_alloc(1024);
    u32 dc=CALL(CreateCompatibleDC,0),bmp=CALL(CreateCompatibleBitmap,dc,32,32);
    CHECK(dc && bmp && CALL(SelectObject,dc,bmp));
    CHECK(CALL(SetPixel,dc,4,5,0x901223)==0x901223 && CALL(GetPixel,dc,4,5)==0x901223);
    CHECK(CALL(GetTextExtentPoint32W,dc,DATA(0x00420041),2,out) && rd32(out));
    CHECK(CALL(DeleteDC,dc) && CALL(DeleteObject,bmp));
    u32 iid=DATA(0xbf798030,0x4da2483a,0x645d99aa,0x009736ed);
    CHECK(!CALL(DirectInput8Create,0,0x800,iid,out,0));
    u32 input=rd32(out);
    CHECK(!METHOD(input,3,DATA(0x6f1d2b60,0x11cfd5a0,0x4544c7bf,0x5453),out,0));
    u32 mouse=rd32(out);
    CHECK(!METHOD(mouse,6,1,DATA(20,16,0,0,512)));
    CHECK(!METHOD(mouse,11,DATA(24,16,2,20,0,0)) && !ZERO(mouse,7));
    w_pack_event(1,0,19);
    CHECK(!METHOD(mouse,9,20,out) && rd32(out)==19);
    CHECK(!METHOD(mouse,9,20,out) && !rd32(out));
    wr32(out+100,1);
    CHECK(!METHOD(mouse,10,20,out,out+100,0) && rd32(out+4)==19 && rd32(out+100)==1);
    wr32(iid,0xbf798031);
    CHECK(!CALL(DirectInput8Create,0,0x800,iid,out,0));
    u32 wide=rd32(out);
    CHECK(!METHOD(wide,3,DATA(0x6f1d2b61,0x11cfd5a0,0x4544c7bf,0x5453),out,0));
    u32 keyboard=rd32(out);
    CHECK(!METHOD(keyboard,0,DATA(0x54d41081,0x4833dc15,0x8f741ba4,0x7981a373),out));
    CHECK(rd32(out)==keyboard && ZERO(keyboard,2)==1 && !ZERO(keyboard,7));
    w_pack_event(0,17,128);
    CHECK(!METHOD(keyboard,9,256,out) && rd8(out+17)==128);
    CHECK(!METHOD(wide,3,DATA(0x6f1d2b70,0x11cfd5a0,0x4544c7bf,0x5453),out,0));
    u32 pad=rd32(out);
    CHECK(!ZERO(pad,7) && !METHOD(pad,9,80,out) && rd32(out+32)==UINT32_MAX);
    CHECK(!CALL(DirectSoundCreate8,0,out,0));
    u32 sound=rd32(out);
    CHECK(w_export(w_module("dsound"),"#9")==w_export(w_module("dsound"),"GetDeviceID"));
    CHECK(!METHOD(sound,3,DATA(36,17,0,0,0,0,0,0,0),out,0));
    u32 primary=rd32(out);
    CHECK(!METHOD(primary,0,DATA(0x279afa84,0x11ce4981,0x200021a5,0x60e50baf),out));
    u32 listener=rd32(out);
    CHECK(!METHOD(listener,11,0x3f000000,1) && !ZERO(listener,17));
    CHECK(!METHOD(listener,4,out) && rd32(out)==0x3f000000);
    u32 api=CALL(Direct3DCreate9,31);
    CHECK(api && ZERO(api,4)==1 && !METHOD(api,14,0,1,out));
    u32 pp=DATA(640,480,22,1,0,0,1,0,1,1,80,0,0,0);
    CHECK(!METHOD(api,16,0,1,0,64,pp,out));
    u32 d=rd32(out);
    CHECK(!METHOD(d,0,DATA(0xd0223b96,0x43fdbf7a,0x3ba4bd92,0xebb9820d),out));
    CHECK(rd32(out)==d && ZERO(d,2)==1);
#ifdef W32_TEST_D3DX9
    CHECK(CALL(D3DXMatrixTranslation,out,0x3f800000,0,0)==out && rd32(out+48)==0x3f800000);
    CHECK(CALL(D3DXMatrixInverse,out,0,out)==out);
    CHECK(!CALL(D3DXCreateSphere,d,0x3f800000,8,4,out+128,0));
    u32 mesh=rd32(out+128);
    CHECK(ZERO(mesh,4)==48 && ZERO(mesh,5)==26 && !ZERO(mesh,2));
    CHECK(!CALL(D3DXCreateSprite,d,out+128) && !ZERO(rd32(out+128),2));
    CHECK(!CALL(D3DXCreateFontA,d,18,0,400,1,0,1,0,0,0,w_string("Arial"),out+128));
    u32 font=rd32(out+128);
    CHECK(METHOD(font,14,0,w_string("Text"),4,DATA(0,0,100,100),1024,0xffffffff)>0 && !ZERO(font,2));
    CHECK(rd32(out+48)==0xbf800000 || rd32(out+48)==0xbf7fffff);
    CHECK(!CALL(D3DXCreateFragmentLinker,d,8,out) && !ZERO(rd32(out),4) && !ZERO(rd32(out),2));
    CHECK(!CALL(D3DXCreateEffectPool,out));
    u32 pool=rd32(out);
    const char *fx="float n; float4 PS():COLOR{return n;} technique Main {pass P {ZEnable=false; PixelShader=compile ps_2_0 PS();}}";
    CHECK(!CALL(D3DXCreateEffect,d,w_string(fx),(u32)strlen(fx),0,0,0,pool,out,out+4));
    u32 effect=rd32(out),tech=METHOD(effect,12,0);
    CHECK(tech && !METHOD(effect,58,tech) && !METHOD(effect,60,tech));
    u32 number=METHOD(effect,9,0,w_string("n"));
    CHECK(number && !METHOD(effect,30,number,0x3f000000));
    CHECK(!METHOD(effect,31,number,out) && rd32(out)==0x3f000000);
    CHECK(!METHOD(effect,63,out,0) && rd32(out)==1 && !METHOD(effect,64,0));
    CHECK(!ZERO(effect,65) && !METHOD(d,58,7,out) && !rd32(out));
    CHECK(!ZERO(effect,66) && !ZERO(effect,67) && !METHOD(d,58,7,out) && rd32(out));
    CHECK(!ZERO(effect,2) && !ZERO(pool,2));
    const char *assembly="ps_1_1\nmov r0, v0\n";
    CHECK(!CALL(D3DXAssembleShader,w_string(assembly),(u32)strlen(assembly),0,0,0,out,out+4));
    u32 blob=rd32(out);
    CHECK(ZERO(blob,4)>=20 && rd32(ZERO(blob,3))==0xffff0101 && !ZERO(blob,2));
    const char *hlsl="float4 main(float4 v:COLOR0):COLOR0 {return v;}";
    CHECK(!CALL(D3DXCompileShader,w_string(hlsl),(u32)strlen(hlsl),0,0,w_string("main"),
                w_string("ps_2_0"),0,out,out+4,0));
    blob=rd32(out);
    CHECK(rd32(ZERO(blob,3))==0xffff0200 && !ZERO(blob,2));
    CHECK(!CALL(D3DXCreateTexture,d,2,2,0,0,21,1,out));
    u32 tex=rd32(out);
    CHECK(!METHOD(tex,18,0,out));
    u32 surf=rd32(out);
    CHECK(!CALL(D3DXLoadSurfaceFromMemory,surf,0,0,DATA(0xffffffff,0xffffffff,0xffffffff,0xffffffff),
                21,8,0,DATA(0,0,2,2),1,0));
    CHECK(!CALL(D3DXFilterTexture,tex,0,0,5));
    CHECK(!METHOD(tex,19,1,out,0,0) && rd32(rd32(out+4))==0xffffffff && !METHOD(tex,20,1));
    CHECK(!CALL(D3DXSaveTextureToFileInMemory,out,3,tex,0));
    blob=rd32(out);
    CHECK(!CALL(D3DXCreateTextureFromFileInMemory,d,ZERO(blob,3),ZERO(blob,4),out));
    CHECK(!ZERO(rd32(out),2) && !ZERO(blob,2) && !ZERO(surf,2) && !ZERO(tex,2));
#endif
    CHECK(!METHOD(d,118,8,out) && !ZERO(rd32(out),2));
    CHECK(!METHOD(d,38,0,out)); u32 back=rd32(out);
    CHECK(!METHOD(d,28,64,64,21,0,0,1,out,0)); u32 rt=rd32(out);
    CHECK(!METHOD(d,37,0,rt) && !METHOD(d,43,0,0,3,0xffff00ff,0x3f800000,0));
    float tile[]={0,0,0,1, 0,60,0,1, 60,0,0,1};
    CHECK(!ZERO(d,41) && !METHOD(d,57,22,1) && !METHOD(d,89,4));
    CHECK(!METHOD(d,83,4,1,copy(tile,sizeof tile),16) && !ZERO(d,42));
    CHECK(!METHOD(d,37,0,back) && !METHOD(rt,13,out,0,16));
    CHECK(rd32(rd32(out+4)+256*8+32)==0xffffffff);
    CHECK(rd32(rd32(out+4)+256*62+248)==0xffff00ff && !ZERO(rt,14));
    u32 conditional=DATA(0xfffe0200,0x0200001f,0x80000000,0x900f0000,
        0x0200002f,0xe00f0800,1,0x01000028,0xe0e40800,
        0x02000001,0xc00f0000,0x90e40000,42,0x02000001,0xc00f0000,0xa0e40000,43,65535);
    CHECK(!METHOD(d,91,conditional,out) && !ZERO(rd32(out),2));
    u32 cubePS=DATA(0xffff0200,0x0200001f,0x98000000,0xa00f0800,0x0200001f,0x80000000,0xb00f0000,
        0x03000042,0x800f0000,0xb0e40000,0xa0e40800,0x02000001,0x800f0800,0x80e40000,65535);
    CHECK(!METHOD(d,106,cubePS,out) && !ZERO(rd32(out),2));
    u32 vs=DATA(0xfffe0101,1,0xc00f0000,0x90e40000,1,0xd00f0000,0xa0e40000,65535);
    u32 ps=DATA(0xffff0101,1,0x800f0000,0x90e40000,65535);
    CHECK(!METHOD(d,91,vs,out)); vs=rd32(out);
    CHECK(!METHOD(d,106,ps,out)); ps=rd32(out);
    u32 ps14=DATA(0xffff0104,1,0x800f0000,0x90e40000,65535);
    CHECK(!METHOD(d,106,ps14,out)); ps14=rd32(out);
    u32 ps20=DATA(0xffff0200,0x0200001f,0x8000000a,0x900f0000,0x02000001,0x800f0800,0x90e40000,65535);
    CHECK(!METHOD(d,106,ps20,out)); ps20=rd32(out);
    u32 vs20=DATA(0xfffe0200,0x0200001f,0x80000000,0x900f0000,
                  0x02000001,0xc00f0000,0x90e40000,0x02000001,0xd00f0000,0xa0e40000,65535);
    CHECK(!METHOD(d,91,vs20,out)); vs20=rd32(out);
    CHECK(METHOD(d,106,DATA(0xffff0200,0x01000001,0x800f0800,65535),out)!=0);
    float tri[]={-.9f,-.7f,.5f,0,0,-1, -.5f,.7f,.5f,0,0,-1, -.1f,-.7f,.5f,0,0,-1};
    float right[]={.1f,-.7f,.5f, .5f,.7f,.5f, .9f,-.7f,.5f};
    u32 v=copy(tri,sizeof tri),v2=copy(right,sizeof right);
    u32 hud=w_alloc(80);
    for (u32 i=0;i<4;++i) {
        float pos[]={290.f+60.f*(i&1),200.f+40.f*(i&2),0,1};
        memcpy(w_ptr(hud+20*i,16,1),pos,16); wr32(hud+20*i+16,0xff0000ff);
    }
    u32 light=w_alloc(104);
    wr32(light,3); wr32(light+4,0x3f800000); wr32(light+72,0x3f800000);
    CHECK(!METHOD(d,51,0,light) && !METHOD(d,53,0,1) && !METHOD(d,57,22,1));
    CHECK(!METHOD(d,94,0,DATA(0,0x3f800000,0,0x3f800000),1));
    CHECK(!METHOD(d,17,0,0,0,0));
    u32 frames=host_arg("--checkpoint-test") ? 129 : 3;
    u32 event=0;
    if (frames>60) {
        CHECK(!METHOD(d,118,8,out));
        event=rd32(out);
    }
    for (u32 i=0;i<frames;++i) {
        /* The original run consumes this event before rewind. Checkpoint
         * 60 must own its own reference until the same read on replay. */
        if (i==57) CHECK(!METHOD(event,6,1));
        if (i==62) {
            wr32(out,0);
            CHECK(!METHOD(event,7,out,4,1) && rd32(out)==1 && !ZERO(event,2));
        }
        if (!w_replaying) g_scrub_arm_next=!i;
        /* Frame 60 must restore scene depth even though the first depth
         * view created above belongs to a smaller render target. Equal
         * depth rejects every triangle if restore allocated a fresh view. */
        if (i==55 || i==75) CHECK(!METHOD(d,57,23,i==55 ? 3 : 4));
        u32 clear=i>=55 && i<75 ? 1 : 3;
        CHECK(!ZERO(d,41) && !METHOD(d,43,0,0,clear,0,0x3f800000,0));
        CHECK(!METHOD(d,89,18) && !METHOD(d,83,4,1,v,24));
        CHECK(!METHOD(d,92,i==2 ? vs20 : vs) && !METHOD(d,107,i==2 ? ps20 : i ? ps14 : ps) && !METHOD(d,89,2));
        CHECK(!METHOD(d,83,4,1,v2,12));
        CHECK(!METHOD(d,92,0) && !METHOD(d,107,0));
        CHECK(!METHOD(d,89,0x44) && !METHOD(d,83,5,2,hud,20));
        CHECK(!ZERO(d,42) && !METHOD(d,17,0,0,0,0));
        CHECK(g_gfx.headless && g_gfx.warp && !g_gfx.swap);
        u32 *row=w_display.pixels+240*640;
        fprintf(stderr,"pixels %08x %08x %08x\n",row[160],row[480],row[320]);
        CHECK(row[160]==0xff0000 && row[480]==0xff00 && row[320]==255);
        if (w_replaying) continue;
        if (!i) {
            ScrubHitStack hit;
            CHECK(scrub_pick_probe(160,240,&hit) && hit.layer[0].draw_id==1);
            CHECK(scrub_pick_probe(480,240,&hit) && hit.layer[0].draw_id==2);
            CHECK(scrub_pick_probe(320,240,&hit) && hit.layer[0].draw_id==3);
            fprintf(stderr,"pick=1,2,3\n"); scrub_pick_close();
        } else CHECK(!scrub_pick_has_frame());
    }
    if (host_arg("--resident-test")) {
        dx9_resident(d,back);
        w_abi(c,0,0);
        return;
    }
    if (host_arg("--clamp-test")) {
        dx9_clamp(d);
        w_abi(c,0,0);
        return;
    }
    dx9_render(d,back);
    dx9_io(d,back,sound,listener,input,wide);
    w_abi(c,0,0);
}
