#include "w32_fixture.h"
#include "w32_calls.h"
#include "w32_history.h"
#include <d3d9.h>
#include "scrub_pick.h"

static void qualify(u32 api,u32 d)
{
    u32 id=0x102100;
    CHECK(!strcmp(w_str(id),"d3d9.dll") && !strcmp(w_str(id+512),"Virtual X800 (Direct3D 11)"));
    CHECK(!strcmp(w_str(id+1024),"\\\\.\\DISPLAY1") && rd32(id+1060)==0x90000);
    CHECK(rd32(id+1064)==0x1414 && rd32(id+1068)==0x8c && rd32(id+1080)==0x5a8a5254);
    CHECK(rd32(id+1100)==0x76543210 && METHOD(api,5,1,0,id) && METHOD(api,5,0,0,0));
    D3DCAPS9 caps;
    memcpy(&caps,w_ptr(0x102600,sizeof caps,0),sizeof caps);
    CHECK(sizeof caps==304 && caps.DeviceType==1 && (caps.DevCaps&D3DDEVCAPS_HWTRANSFORMANDLIGHT));
    CHECK(caps.MaxStreams==16 && caps.MaxActiveLights==8 && caps.MaxTextureBlendStages==8);
    CHECK(caps.MaxSimultaneousTextures==8 && caps.MaxVertexShaderConst==256);
    CHECK(caps.VertexShaderVersion==0xfffe0200 && caps.PixelShaderVersion==0xffff0200);
    CHECK(caps.PixelShader1xMaxValue==8 && caps.DeclTypes==0x3ff);
    CHECK(caps.MaxPrimitiveCount==1048576 && caps.MaxVertexIndex==1048575);
    CHECK((caps.TextureOpCaps&D3DTEXOPCAPS_DOTPRODUCT3) && (caps.StencilCaps&255)==255);
    CHECK((caps.RasterCaps&D3DPRASTERCAPS_DEPTHBIAS) && (caps.PrimitiveMiscCaps&D3DPMISCCAPS_BLENDOP));
    CHECK((caps.SrcBlendCaps&0x27ff)==0x27ff && caps.DestBlendCaps==caps.SrcBlendCaps);
    CHECK((caps.TextureCaps&D3DPTEXTURECAPS_MIPCUBEMAP) && (caps.TextureCaps&D3DPTEXTURECAPS_VOLUMEMAP));
    u32 p=w_alloc(304);
    CHECK(!METHOD(d,7,p) && !memcmp(w_ptr(p,304,0),&caps,304));
    CHECK(!METHOD(api,8,0,p) && rd32(p+12)==22 && ZERO(d,4)==(256u<<20));
    CHECK(METHOD(api,10,0,1,22,1,3,60) && METHOD(api,10,0,1,22,2,4,75));
    CHECK(METHOD(api,12,0,1,22,60,75) && METHOD(api,9,0,1,22,60,1));
}

static void float_copy(u32 d,u32 p)
{
    /* Float RTT blits must not clamp negative or >1 channels or truncate
     * mantissas through the legacy 8-bit color path. */
    CHECK(!METHOD(d,28,2,2,D3DFMT_R32F,0,0,1,p,0));
    u32 from=rd32(p);
    CHECK(!METHOD(d,28,4,4,D3DFMT_R32F,0,0,0,p,0));
    u32 to=rd32(p);
    CHECK(!METHOD(from,13,p,0,0));
    u32 bits=rd32(p+4);
    for (u32 i=0;i<4;++i) wr32(bits+i*4,i&1 ? 0x3fc00000 : 0xbf800000);
    CHECK(!ZERO(from,14));
    for (u32 filter=1;filter<=2;++filter) {
        CHECK(!METHOD(d,34,from,0,to,0,filter));
        CHECK(!METHOD(to,13,p,0,16));
        bits=rd32(p+4);
        CHECK(rd32(bits)==0xbf800000 && rd32(bits+12)==0x3fc00000);
        CHECK(rd32(bits+4)==(filter==1 ? 0xbf800000u : 0xbec00000u));
        CHECK(!ZERO(to,14));
    }
    CHECK(!ZERO(to,2) && !ZERO(from,2));
}

static void process(u32 d)
{
    u32 p=w_alloc(64);
    CHECK(!METHOD(d,26,60,0,0,0,p,0) && !METHOD(d,26,64,0,0x112,0,p+4,0));
    u32 vb=rd32(p),dst=rd32(p+4);
    CHECK(!METHOD(vb,11,0,0,p,0));
    memcpy(w_ptr(rd32(p),60,1),w_ptr(0x102b00,60,0),60);
    wr32(rd32(p)+32,0x3f000000);
    CHECK(!ZERO(vb,12) && !METHOD(d,100,0,vb,0,20));
    CHECK(!METHOD(dst,11,0,0,p,0));
    memset(w_ptr(rd32(p),64,1),0x55,64);
    CHECK(!ZERO(dst,12) && !METHOD(d,77,1));
    CHECK(METHOD(d,85,0,1,2,dst,0,1) && METHOD(d,85,3,0,1,dst,0,1));
    CHECK(!METHOD(d,85,1,1,1,dst,0,1) && !METHOD(dst,11,0,0,p,16));
    u32 q=rd32(p);
    float xyz[3];
    memcpy(xyz,w_ptr(q+32,12,0),12);
    CHECK(xyz[0]==320 && xyz[1]>47.99f && xyz[1]<48.01f && xyz[2]==.5f);
    CHECK(rd32(q)==0x55555555 && rd32(q+44)==0x55555555 && rd32(q+56)==0x3f000000);
    CHECK(!ZERO(dst,12) && !METHOD(d,77,0) && !METHOD(d,100,0,0,0,0));
    CHECK(!ZERO(vb,2) && !ZERO(dst,2));
}

static void surfaces(u32 d)
{
    u32 p=w_alloc(128);
    CHECK(!METHOD(d,28,4,4,21,0,0,1,p,0));
    u32 rt=rd32(p);
    CHECK(!METHOD(d,35,rt,0,0xff123456));
    wr32(p,1); wr32(p+4,1); wr32(p+8,3); wr32(p+12,3);
    CHECK(!METHOD(d,35,rt,p,0xff0000ff) && !METHOD(rt,13,p,0,16));
    u32 data=rd32(p+4);
    CHECK(rd32(data)==0xff123456 && rd32(data+20)==0xff0000ff && rd32(data+60)==0xff123456);
    CHECK(METHOD(d,35,rt,0,0) && !ZERO(rt,14) && !ZERO(rt,2));
    CHECK(!METHOD(d,45,16,p) && rd32(p)==0x3f800000);
    wr32(p+32,0x3f000000);
    CHECK(!METHOD(d,44,16,p) && !METHOD(d,45,16,p+64) && rd32(p+96)==0x3f000000);
}

/* A rejected stencil draw must leave the target untouched. The second
 * draw samples the translated U coordinate and masks the green channel. */
static void fixed_draw(u32 d)
{
    u32 p=w_alloc(32);
    CHECK(!METHOD(d,38,0,p) && !METHOD(d,28,4,4,21,0,0,1,p+4,0));
    u32 back=rd32(p),rt=rd32(p+4);
    CHECK(!METHOD(d,23,2,1,1,0,21,1,p,0));
    u32 tex=rd32(p);
    CHECK(!METHOD(tex,19,0,p,0,0));
    wr32(rd32(p+4),0xff0000ff); wr32(rd32(p+4)+4,0xffffff00);
    CHECK(!METHOD(tex,20,0) && !METHOD(d,65,0,tex));
    CHECK(!METHOD(d,37,0,rt) && !METHOD(d,57,22,1) && !METHOD(d,57,52,1));
    CHECK(!METHOD(d,57,56,3) && !METHOD(d,57,57,1) && !METHOD(d,57,168,5));
    CHECK(!METHOD(d,89,0x104) && !METHOD(d,67,0,24,2) && !METHOD(d,67,0,1,2));
    float quad[][6]={{-1,-1,.5f,1,.25f,0},{5,-1,.5f,1,.25f,0},
        {-1,5,.5f,1,.25f,0},{5,5,.5f,1,.25f,0}};
    u32 v=w_alloc(sizeof quad);
    memcpy(w_ptr(v,sizeof quad,1),quad,sizeof quad);
    CHECK(!ZERO(d,41) && !METHOD(d,43,0,0,7,0xff003300,0x3f800000,0));
    for (u32 i=0;i<2;++i) {
        CHECK(!METHOD(d,57,57,1-i) && !METHOD(d,83,5,2,v,24));
        CHECK(!METHOD(rt,13,p,0,16));
        CHECK(rd32(rd32(p+4)+20)==(i ? 0xffff3300u : 0xff003300u));
        CHECK(!ZERO(rt,14));
    }
    CHECK(!ZERO(d,42) && !METHOD(d,37,0,back) && ZERO(back,2));
    CHECK(!METHOD(d,57,168,15) && !METHOD(d,65,0,0) && !ZERO(tex,2) && !ZERO(rt,2));
}

/* Draw two halves into a texture, then show it with one screen quad. The
 * pick must name the halves, and a smaller quad must name itself. */
static void scene_quad(u32 d)
{
    u32 p=w_alloc(32),v=w_alloc(96);
    CHECK(!METHOD(d,38,0,p) && !METHOD(d,23,640,480,1,1,22,0,p+4,0));
    u32 back=rd32(p),tex=rd32(p+4);
    CHECK(!METHOD(tex,18,0,p));
    u32 rt=rd32(p);
    CHECK(!METHOD(d,92,0) && !METHOD(d,107,0));
    for (u32 pass=0;pass<2;++pass) {
        if (!w_replaying) g_scrub_arm_next=1;
        CHECK(!METHOD(d,37,0,rt) && !METHOD(d,65,0,0) && !METHOD(d,89,0x44) && !METHOD(d,57,7,0) && !METHOD(d,57,52,0));
        CHECK(!METHOD(d,57,22,1) && !METHOD(d,67,0,1,2) && !METHOD(d,67,0,3,0) && !METHOD(d,67,0,2,0) && !METHOD(d,67,0,24,0));
        CHECK(!ZERO(d,41) && !METHOD(d,43,0,0,1,0,0,0));
        for (u32 i=0;i<2;++i) {
            for (u32 j=0;j<4;++j) {
                float pos[]={320.f*i+320.f*(j&1),240.f*(j&2),0,1};
                memcpy(w_ptr(v+20*j,16,1),pos,16); wr32(v+20*j+16,i ? 0xff00ff00 : 0xffff0000);
            }
            CHECK(!METHOD(d,83,5,2,v,20));
        }
        float inset=pass ? 40.f : 0;
        for (u32 j=0;j<4;++j) {
            float pos[]={inset+(640-2*inset)*(j&1)-.5f,240.f*(j&2)-.5f,0,1,(float)(j&1),(float)(j>>1)};
            memcpy(w_ptr(v+24*j,24,1),pos,24);
        }
        CHECK(!METHOD(d,37,0,back) && !METHOD(d,65,0,tex) && !METHOD(d,89,0x104) && !METHOD(d,67,0,2,2));
        CHECK(!METHOD(d,83,5,2,v,24) && !ZERO(d,42) && !METHOD(d,65,0,0) && !METHOD(d,17,0,0,0,0));
        for (u32 i=0;i<2;++i) {
            CHECK(w_display.pixels[240*640+160+320*i]==(i ? 0xff00u : 0xff0000u));
            ScrubHitStack hit;
            if (w_replaying) continue;
            CHECK(scrub_pick_probe(160+320*(int)i,240,&hit) && hit.count);
            CHECK(hit.layer[0].draw_id==(pass ? 3 : i+1));
        }
        if (!w_replaying) scrub_pick_close();
    }
    CHECK(!METHOD(d,57,7,1) && !ZERO(rt,2) && !ZERO(tex,2) && ZERO(back,2));
    fprintf(stderr,"scene picks=1,2 then 3\n");
}

void xb_fn_00101000(XbCpu *c)
{
    wr32(0x102100+1100,0x76543210);
    memset(w_ptr(0x102900,220,1),255,220);
    CHECK(!w_callback(0x101100,NULL,0,0));
    u32 api=rd32(0x102000),d=rd32(0x102004);
    qualify(api,d);
    surfaces(d);
    fixed_draw(d);
    CHECK(!w_callback(0x101600,NULL,0,0));
    process(d);
    u32 p=w_alloc(16);
    wr32(0x102a40,0xffff0102);
    CHECK(!METHOD(d,106,0x102a40,p) && !ZERO(rd32(p),2));
    const u32 values[]={0x7f80,0xfdf0,0x00ff7f80};
    const u32 formats[]={60,61,62,0x32545844,0x34545844};
    const u32 expected[]={0xff00,0xffff,0xffff,0xffffff,0x80ff00};
    for (u32 i=0;i<5;++i) {
        u32 size=i==3 ? 4 : 1;
        CHECK(!METHOD(d,23,size,size,1,0,formats[i],1,p,0));
        u32 tex=rd32(p);
        CHECK(!METHOD(tex,19,0,p,0,0) && rd32(p)==(i<2 ? 2u : i==2 ? 4u : 16u));
        if (i<3) memcpy(w_ptr(rd32(p+4),rd32(p),1),values+i,rd32(p));
        else {
            u32 q=rd32(p+4);
            wr32(q,UINT32_MAX); wr32(q+4,UINT32_MAX);
            wr32(q+8,i==3 ? 0xffff : 0x7e0); wr32(q+12,0);
        }
        CHECK(!METHOD(tex,20,0) && !METHOD(d,65,0,tex) && ZERO(tex,2)==1);
        wr32(0x102014,0xff112233+i);
        CHECK(!w_callback(0x101a00,NULL,0,0));
        CHECK(g_gfx.headless && g_gfx.warp && !g_gfx.swap);
        CHECK(w_display.pixels[0]==0x112233+i);
        CHECK(w_display.pixels[240*640+320]==expected[i]);
    }
    /* Repeat earlier golden pictures with equivalent signed
     * Q8W8V8U8, G16R16F and A16B16G16R16F source texels. */
    const u32 typed[]={D3DFMT_Q8W8V8U8,D3DFMT_G16R16F,D3DFMT_A16B16G16R16F};
    for (u32 i=0;i<3;++i) {
        CHECK(!METHOD(d,23,1,1,1,0,typed[i],1,p,0));
        u32 tex=rd32(p);
        CHECK(!METHOD(tex,19,0,p,0,0) && rd32(p)==(i==2 ? 8u : 4u));
        wr32(rd32(p+4),i ? 0x3c00bc00 : 0x7f007f80);
        if (i==2) wr32(rd32(p+4)+4,0x3c003c00);
        CHECK(!METHOD(tex,20,0) && !METHOD(d,65,0,tex) && ZERO(tex,2)==1);
        CHECK(!METHOD(d,38,0,p));
        u32 back=rd32(p);
        CHECK(!ZERO(d,41) && !METHOD(d,43,0,0,7,0xff112235,0x3f800000,7));
        CHECK(!METHOD(d,83,4,1,0x102b00,20) && !ZERO(d,42));
        CHECK(!METHOD(back,13,p,0,16));
        CHECK((rd32(rd32(p+4)+240*rd32(p)+320*4)&0xffffff)==expected[i==2 ? 2 : 0]);
        CHECK(!ZERO(back,14));
        ZERO(back,2);
    }
    float_copy(d,p);
    /* Finish the typed draws before arming the next frame for picking. */
    CHECK(!METHOD(d,17,0,0,0,0));
    scene_quad(d);
    CHECK(rd32(0x102020)==38);
    for (u32 i=0;i<rd32(0x102020);++i) CHECK(!rd32(0x102900+4*i));
    w_abi(c,0,0);
}
