/* Synthetic SM1 and SM2 tokens, generated geometry and 1x1 textures.
 * Submit through the PE32 COM ABI and inspect the WARP presentation. */
#include "w32_fixture.h"
#include "d3d9/dx9.h"
#include "w32_history.h"
#include "scrub_pick.h"

static u32 data(const void *bytes,u32 n)
{
    u32 p=w_alloc(n);
    memcpy(w_ptr(p,n,1),bytes,n);
    return p;
}
#define DATA(...) data(ARGS(__VA_ARGS__),sizeof ARGS(__VA_ARGS__))
#define ONE 0x3f800000u
#define RS(k,v) CHECK(!METHOD(d,57,k,v))
#define TSS(i,k,v) CHECK(!METHOD(d,67,i,k,v))

static u32 texture(u32 d,u32 color)
{
    u32 out=w_alloc(8);
    CHECK(!METHOD(d,23,1,1,1,0,21,1,out,0));
    u32 t=rd32(out);
    CHECK(!METHOD(t,19,0,out,0,0));
    wr32(rd32(out+4),color);
    CHECK(!METHOD(t,20,0));
    return t;
}

static void probe(int x,u32 rgb,u32 id)
{
    fprintf(stderr,"probe %d got=%08x expected=%08x\n",x,w_display.pixels[640*240+x],rgb);
    CHECK(w_display.pixels[640*240+x]==rgb);
    if (!w_replaying) {
        ScrubHitStack hit;
        CHECK(scrub_pick_probe(x,240,&hit) && hit.count);
        CHECK(hit.layer[0].draw_id==id);
    }
}

static void start(u32 d)
{
    if (!w_replaying) g_scrub_arm_next=1;
    CHECK(!ZERO(d,41) && !METHOD(d,43,0,0,3,0,ONE,0));
}

static void present(u32 d)
{
    CHECK(!ZERO(d,42) && !METHOD(d,17,0,0,0,0));
}

static u32 shader(u32 d,u32 slot,u32 p)
{
    u32 out=w_alloc(4);
    CHECK(!METHOD(d,slot,p,out));
    return rd32(out);
}

#include "w32_dx9_clamp.h"

static void legacy_instructions(u32 d)
{
    u32 vs=shader(d,91,DATA(0xfffe0101,
        1,0xb0010000,0x90000001,20,0xc00f0000,0x90e40000,0xa0e42004,
        78,0x800f0000,0x90000002,79,0x800f0001,0x90000003,
        17,0xd00f0000,0x80e40000,0x80e40001,16,0xd00f0001,0x90e40001,
        23,0xe0070007,0x90e40000,0xa0e40000,1,0xc0010001,0x90000002,65535));
    CHECK(!ZERO(vs,2));
    u32 ps=shader(d,106,DATA(0xffff0101,66,0xb00f0000,
        73,0xb00f0001,0xb4e40000,73,0xb00f0002,0xb4e40000,
        76,0xb00f0003,0xb4e40000,0xa0e40000,1,0x800f0000,0xb0e40003,65535));
    CHECK(!ZERO(ps,2));
    u32 out=w_alloc(4);
    CHECK(METHOD(d,91,DATA(0xfffe0200,0x03000001,0xc00f0000,0xa0e42000,0xb0000001,65535),out));
    CHECK(METHOD(d,91,DATA(0xfffe0200,0x03000025,0x80030000,0x90000000,0xa0e40001,
        0x02000001,0xc00f0000,0x90e40000,65535),out));
    CHECK(METHOD(d,106,DATA(0xffff0101,73,0xb00f0001,0xb4e40000,65535),out));
}

static void sm1(u32 d,u32 white)
{
    /* Dot the input normal with a local light and modulate a texture.
     * Bias and scale cancel on white, complementary color supplies blue. */
    u32 vs=shader(d,91,DATA(0xfffe0101,
        81,0xa00f0003,0,0,ONE,0,1,0xc00f0000,0x90e40000,
        8,0xd00f0000,0x90e40001,0xa0e40003,1,0xe00f0000,0x90e40002,65535));
    u32 ps=shader(d,106,DATA(0xffff0101,66,0xb00f0000,5,0x811f0000,0xb2e40000,0x90e40000,
        5,0x800f0000,0x80e40000,0xa0e40000,65535));
    u32 ps14=shader(d,106,DATA(0xffff0104,66,0x800f0001,0xb0e40000,0xfffd,
        5,0x800f0000,0x80e40001,0xa6e40000,65535));
    /* PS 1.3 uses implicit texture destinations and scalar alpha for CND. */
    u32 ps13=shader(d,106,DATA(0xffff0103,66,0xb00f0000,1,0x800f0000,0xa6e40000,
        80,0x80070000,0x80ff0000,0x80e40000,0xb0e40000,
        0x0002fffe,0,65535,0x40000001,0x80080000,0xb0ff0000,65535));
    float tri[]={-.95f,-.9f,.5f,0,0,1,0,0, -.65f,.9f,.5f,0,0,1,0,0, -.35f,-.9f,.5f,0,0,1,0,0};
    start(d);
    CHECK(!METHOD(d,65,0,white) && !METHOD(d,65,1,white) && !METHOD(d,89,0x112) && !METHOD(d,92,vs));
    CHECK(!METHOD(d,109,0,DATA(ONE,ONE,0,0),1));
    for (u32 i=0;i<3;++i) {
        CHECK(!METHOD(d,107,i==1 ? ps13 : i ? ps14 : ps));
        if (i==2) { RS(28,1); RS(34,0xff00ff00); RS(35,3); RS(37,0x3e800000); }
        CHECK(!METHOD(d,83,4,1,data(tri,sizeof tri),32));
        for (u32 j=0;j<24;j+=8) tri[j]+=.65f;
    }
    present(d);
    probe(112,0xffff00,1); probe(320,0xff,2); probe(528,0xff00,3);
    fprintf(stderr,"shader picks=1,2,3\n");
    if (!w_replaying) scrub_pick_close();
    RS(28,0); RS(35,0); RS(37,ONE);
}

static u32 buffer(u32 d,u32 slot,const void *bytes,u32 n)
{
    u32 p=w_alloc(4);
    CHECK(!METHOD(d,slot,n,0,slot==27 ? 101 : 0,0,p,0));
    u32 b=rd32(p);
    CHECK(!METHOD(b,11,0,n,p,0));
    memcpy(w_ptr(rd32(p),n,1),bytes,n);
    CHECK(!ZERO(b,12)); return b;
}

static u32 cube_mip(u32 d)
{
    u32 out=w_alloc(16);
    CHECK(!METHOD(d,25,2,0,0,21,1,out,0));
    u32 cube=rd32(out);
    CHECK(ZERO(cube,13)==2);
    CHECK(!METHOD(cube,18,0,1,out));
    u32 view=rd32(out);
    CHECK(!METHOD(cube,19,0,1,out,0,0));
    CHECK(METHOD(view,13,out+8,0,0) && rd32(out)==4);
    wr32(rd32(out+4),UINT32_MAX);
    CHECK(METHOD(cube,20,1,1) && !METHOD(cube,20,0,1));
    CHECK(!METHOD(view,13,out,0,16) && rd32(rd32(out+4))==UINT32_MAX);
    CHECK(!ZERO(view,14) && !ZERO(view,2));
    CHECK(!METHOD(cube,19,5,1,out,0,0));
    wr32(rd32(out+4),0xff0000ff);
    CHECK(!METHOD(cube,20,5,1));
    CHECK(!METHOD(cube,11,1) && ZERO(cube,12)==1);
    return cube;
}

static void sm2(u32 d,u32 back,u32 white)
{
    /* Declaration order differs from v-register order. Stream one is a
     * half-float instance coordinate used for c[a0.x+1]. */
    u32 vs=shader(d,91,DATA(0xfffe0200,
        0x0200001f,0x80000000,0x900f0004,0x0200001f,0x80000005,0x900f0002,
        0x0200002e,0xb0020000,0x90000002,
        /* Preserve cyan only if sincos(0) returns (cos,sin) = (1,0). */
        0x03000001,0x800f0000,0xa0e42001,0xb0550000,
        0x04000025,0x80030001,0xa0000003,0xa0e40004,0xa0e40005,
        0x04000004,0xd00f0000,0x80e40000,0x80000001,0x80550001,
        0x02000001,0xc00f0000,0x90e40004,0x02000001,0xe00f0000,0x90e40002,65535));
    u32 ps=shader(d,106,DATA(0xffff0200,
        0x0200001f,0x8000000a,0x900f0000,0x0200001f,0x80000000,0xb00f0000,
        0x0200001f,0x90000000,0xa00f080f,0x0200001f,0x98000000,0xa00f0801,
        0x03010042,0x800f0000,0xb0e40000,0xa0e4080f,
        0x03020042,0x800f000b,0xb0e40000,0xa0e40801,
        0x03000005,0x800f0000,0x80e40000,0x80e4000b,
        0x03000008,0x800f0001,0x80e40000,0xa0e40001,
        0x04000004,0x800f0002,0x80e40001,0x90e40000,0xa0e40002,
        0x04000012,0x800f0800,0xa0e40003,0x80e40002,0xa0e40002,
        0x02000001,0x900f0800,0xa0000002,65535));
    u32 out=w_alloc(64);
    CHECK(!METHOD(d,86,DATA(0,2,1,0x0005000f,255,17),out));
    CHECK(!METHOD(d,87,rd32(out)));
    float v[]={-1,-1,.5f,0,1,.5f,1,-1,.5f};
    u32 uv[]={0,0x3c00,0x4000};
    u16 idx[]={0,1,2};
    CHECK(!METHOD(d,100,0,buffer(d,26,v,sizeof v),0,12));
    CHECK(!METHOD(d,100,1,buffer(d,26,uv,sizeof uv),4,4));
    CHECK(!METHOD(d,101,1,out,out+4,out+8) && rd32(out+4)==4 && rd32(out+8)==4);
    CHECK(!METHOD(d,102,0,0x40000002) && !METHOD(d,102,1,0x80000001));
    CHECK(!METHOD(d,103,1,out) && rd32(out)==0x80000001 && METHOD(d,102,0,0x80000001));
    CHECK(!METHOD(d,104,buffer(d,27,idx,sizeof idx)));
    CHECK(!METHOD(d,92,vs) && !METHOD(d,107,ps));
    CHECK(!METHOD(d,94,2,DATA(ONE,0,0,ONE,0,ONE,ONE,ONE),2));
    CHECK(!METHOD(d,109,1,DATA(ONE,0,0,0,0,0,0,0,ONE,ONE,ONE,ONE),3));
    for (u32 k=96;k<=111;k+=15) {
        CHECK(!METHOD(d,k,15,DATA(7,8,9,10),1) && !METHOD(d,k+1,15,out,1) && rd32(out+12)==10);
        CHECK(!METHOD(d,k+2,15,DATA(3),1) && !METHOD(d,k+3,15,out,1) && rd32(out)==1);
        CHECK(METHOD(d,k,15,out,2));
    }
    CHECK(!METHOD(d,40,out)); u32 old=rd32(out);
    CHECK(!METHOD(d,29,64,64,75,0,0,0,out,0)); u32 depth=rd32(out);
    CHECK(!METHOD(d,23,64,64,1,1,21,0,out,0)); u32 tex=rd32(out);
    CHECK(!METHOD(tex,18,0,out)); u32 rt=rd32(out);
    start(d);
    CHECK(!METHOD(d,37,0,rt) && !METHOD(d,39,depth) && !METHOD(d,43,0,0,7,0,ONE,0));
    CHECK(!METHOD(d,65,1,cube_mip(d)) && !METHOD(d,69,1,7,1));
    CHECK(!METHOD(d,65,0,0) && !METHOD(d,65,15,white) && METHOD(d,65,16,white));
    CHECK(!METHOD(d,69,15,1,3) && !METHOD(d,68,15,1,out) && rd32(out)==3);
    CHECK(METHOD(d,67,8,1,2) && METHOD(d,69,16,1,3));
    CHECK(!METHOD(d,82,4,0,0,3,0,1));
    CHECK(!METHOD(d,37,0,back) && !METHOD(d,39,old));
    CHECK(!METHOD(d,34,rt,0,back,0,1));
    CHECK(!METHOD(back,13,out,0,16));
    CHECK(rd32(rd32(out+4)+240*2560+1280)==0xffff && !ZERO(back,14));
    CHECK(!METHOD(tex,19,0,out,0,16) && rd32(rd32(out+4)+32*256+128)==0xff00ffff);
    CHECK(!METHOD(tex,20,0));
    CHECK(!METHOD(d,82,4,0,0,3,0,1));
    int replay=w_replaying;
    present(d);
    if (!replay) {
        probe(320,0xffff,2);
        /* The 64x64 point stretch covers a fringe outside the final triangle. */
        CHECK(scrub_pick_draw_info(1)->pixel_count==672);
        CHECK(scrub_pick_draw_info(2)->pixel_count==153280);
        scrub_pick_close();
    }
    CHECK(!METHOD(d,65,15,0));
    CHECK(!METHOD(d,102,0,1) && !METHOD(d,102,1,1));
    CHECK(!METHOD(d,92,0) && !METHOD(d,107,0));
}

#ifdef W32_TEST_D3DX9
static void effect(u32 d,u32 tex,u32 quad)
{
    const char *hlsl="float4 Color:register(c7); float4 main():COLOR{return Color;}";
    u32 args=w_alloc(128);
    CHECK(!CALL(D3DXCompileShader,w_string(hlsl),(u32)strlen(hlsl),0,0,w_string("main"),
                w_string("ps_2_0"),0,args,args+4,args+8));
    u32 table=rd32(args+8),blob=rd32(args);
    CHECK(table && ZERO(table,3) && ZERO(table,4) && !METHOD(table,5,args));
    CHECK(rd32(args+4)==0xffff0200 && rd32(args+8)==1);
    u32 id=METHOD(table,9,0,w_string("Color"));
    wr32(args+64,1);
    CHECK(id && !METHOD(table,6,id,args,args+64) && rd32(args+8)==7);
    CHECK(!METHOD(table,19,d,id,DATA(0,ONE,0,ONE)) && !METHOD(d,110,7,args,1));
    CHECK(rd32(args+4)==ONE && !ZERO(table,2) && !ZERO(blob,2));
    const char *source="float4x4 M; float4 Tint; float Scale; texture Image;"
        "sampler2D S=sampler_state {Texture=<Image>;};"
        "float4 PS(float2 uv:TEXCOORD0):COLOR{return tex2D(S,uv)*mul(Tint,M)*Scale;}"
        "technique Lit {pass P {TextureTransform[0]=<M>; WorldTransform[1]=<M>; PixelShader=compile ps_2_0 PS();}}";
    u32 out=w_alloc(80);
    CHECK(!CALL(D3DXCreateEffect,d,w_string(source),(u32)strlen(source),0,0,0,0,out,out+4));
    u32 fx=rd32(out),tech=METHOD(fx,13,w_string("Lit")),t=METHOD(fx,9,0,w_string("Image"));
    CHECK(t && tech && !METHOD(fx,58,tech));
    CHECK(!METHOD(fx,52,t,tex) && !METHOD(fx,53,t,out) && rd32(out)==tex);
    ZERO(tex,2);
    u32 m=DATA(ONE,0,0,0,0,ONE,0,0,0,0,ONE,0,0,0,0,ONE);
    /* The SDK's reciprocal on x64 can round 1/w down by one ULP. */
    CHECK(CALL(D3DXVec3TransformCoord,out,DATA(ONE,0,0),m)==out);
    CHECK((rd32(out)==ONE || rd32(out)==ONE-1) && !rd32(out+4) && !rd32(out+8));
    CHECK(CALL(D3DXMatrixInverse,out,out+64,m)==out && rd32(out+64)==ONE);
    /* Commit must replace the texture and transform red into magenta. */
    CHECK(!METHOD(fx,52,t,0));
    CHECK(!METHOD(fx,38,w_string("M"),m));
    CHECK(!METHOD(fx,34,w_string("Tint"),DATA(ONE,0,0,ONE)));
    CHECK(!METHOD(fx,30,w_string("Scale"),0));
    CHECK(!METHOD(d,65,15,tex));
    CHECK(!METHOD(fx,63,out,0) && rd32(out)==1 && !METHOD(fx,64,0));
    CHECK(!METHOD(d,65,15,0));
    wr32(m+8,ONE);
    CHECK(!METHOD(fx,38,w_string("M"),m) && !METHOD(fx,52,t,tex));
    CHECK(!METHOD(fx,30,w_string("Scale"),ONE) && !ZERO(fx,65));
    CHECK(!METHOD(d,45,16,out) && rd32(out+8)==ONE);
    CHECK(!METHOD(d,45,257,out) && rd32(out+8)==ONE);
    CHECK(!METHOD(d,83,5,2,quad,40));
    CHECK(!ZERO(fx,66) && !ZERO(fx,67) && !ZERO(fx,2));
    CHECK(!METHOD(d,45,16,out) && !rd32(out+8));
    CHECK(!METHOD(d,45,257,out) && !rd32(out+8));
    CHECK(!METHOD(d,64,15,out) && rd32(out)==tex);
    ZERO(tex,2);
    CHECK(!METHOD(d,65,15,0));
    CHECK(!METHOD(d,108,out) && !rd32(out));
}
#endif

static void stages(u32 d,u32 white)
{
    u32 red=texture(d,0xffff0000),blue=texture(d,0x800000ff),green=texture(d,0xff00ff00);
    float quad[][10]={{0,0,0,1},{640,0,0,1},{0,480,0,1},{640,480,0,1}};
    u32 p=data(quad,sizeof quad);
    start(d);
    CHECK(!METHOD(d,89,0x304) && !METHOD(d,65,0,red) && !METHOD(d,65,1,green) && !METHOD(d,65,2,blue));
    TSS(0,1,4); TSS(1,1,7); TSS(1,4,3); TSS(2,1,13); TSS(2,4,2); TSS(2,11,2);
    CHECK(!METHOD(d,83,5,2,p,40));
    RS(15,1); RS(25,5); RS(24,128);
    CHECK(!METHOD(d,83,5,2,p,40));
    RS(15,0);
    for (u32 i=0;i<4;++i) if (!(i&1)) wr32(p+40*i,0x43a00000);
    /* A smaller target on the same depth surface keeps the scene's depth. */
    u32 out=w_alloc(4);
    CHECK(!METHOD(d,38,0,out)); u32 back=rd32(out);
    CHECK(!METHOD(d,28,64,64,21,0,0,0,out,0)); u32 rt=rd32(out);
    CHECK(!METHOD(d,37,0,rt) && !METHOD(d,43,0,0,3,0,ONE,0) && !METHOD(d,37,0,back));
    ZERO(rt,2); ZERO(back,2);
    RS(23,3);
#ifdef W32_TEST_D3DX9
    effect(d,white,p);
#else
    CHECK(!METHOD(d,65,0,white)); TSS(1,1,1); TSS(0,1,2); TSS(0,2,3); RS(60,0xffff00ff);
    /* A disabled stage may keep a texture that is locked. */
    u32 lock=w_alloc(8);
    CHECK(!METHOD(green,19,0,lock,0,0) && !METHOD(d,83,5,2,p,40) && !METHOD(green,20,0));
#endif
    RS(23,4);
    present(d);
    probe(160,0x7f7f80,1); probe(480,0xff00ff,3);
    if (!w_replaying) CHECK(!scrub_pick_draw_info(2)->pixel_count);
    fprintf(stderr,"stage picks=1,2,3\n");
    if (!w_replaying) scrub_pick_close();
}

#include "w32_dx9_inventory.h"
#include "w32_dx9_resident.h"

void dx9_render(u32 d,u32 back)
{
    u32 white=texture(d,UINT32_MAX);
#ifdef W32_TEST_D3DX9
    u32 hold=w_alloc(4);
    CHECK(!CALL(D3DXCreateEffectPool,hold));
    u32 pool=rd32(hold);
#endif
    legacy_instructions(d);
    sm1(d,white);
    sm2(d,back,white);
    stages(d,white);
    for (u32 i=0;i<16;++i) CHECK(!METHOD(d,65,i,0));
#ifdef W32_TEST_D3DX9
    CHECK(!ZERO(pool,2));
    inventory(d);
#endif
    private_shaders(d);
}
