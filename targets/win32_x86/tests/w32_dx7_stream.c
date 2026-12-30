/* Compare packed DX7 inputs with the canonical FFVertex path on WARP.
 * Keep these extra draws outside the two recorded regression frames. */
#include "w32_fixture.h"
#include "d3d7/dx7.h"

static u32 reference[640*480],actual[640*480];

static void draw_formats(int packed)
{
    FFState s;
    ff_defaults(&s,640,480);
    s.rs[22]=1; s.rs[137]=0;
    s.stage[0][1]=1;
    CHECK(ff_begin(w_frames,dx.depth));
    ff_clear(3,0,1,0);
    for (u32 k=0;k<48;++k) {
        u32 fvf=(k&1 ? 4 : 2)|(k&2 ? 16 : 0)|(k&4 ? 64 : 0)|(k&8 ? 128 : 0)|((k/16)<<8);
        u32 pos=k&1 ? 16 : 12;
        FFVertex v[3]={0};
        u8 bytes[3*sizeof(FFVertex)],*p=bytes;
        for (u32 i=0;i<3;++i) {
            float x=(float)(k%8)*80+8+(i==1 ? 64.f : 0.f);
            float y=(float)(k/8)*80+8+(i==2 ? 64.f : 0.f);
            v[i].p[0]=k&1 ? x : x/320-1;
            v[i].p[1]=k&1 ? y : 1-y/240;
            v[i].p[2]=.5f; v[i].p[3]=1;
            v[i].diffuse=k&4 ? 0xff004080u+0x110000u*i : UINT32_MAX;
            v[i].specular=k&8 ? 0xff080400u : 0xff000000u;
            memcpy(p,v[i].p,pos); p+=pos;
            if (k&2) { v[i].n[2]=1; memcpy(p,v[i].n,12); p+=12; }
            if (k&4) { memcpy(p,&v[i].diffuse,4); p+=4; }
            if (k&8) { memcpy(p,&v[i].specular,4); p+=4; }
            for (u32 j=0;j<2*(k/16);++j) v[i].uv[j]=(float)(i+j);
            memcpy(p,v[i].uv,8*(k/16)); p+=8*(k/16);
        }
        FFDraw d={.prim=4,.count=3,.fvf=fvf,.width=640,.height=480,.vertices=v};
        if (packed) { d.stride7=(u32)(p-bytes)/3; d.inputs=bytes; }
        CHECK(ff_draw(&s,&d));
    }
    CHECK(ff_read(packed ? actual : reference,640,480,0));
}

/* A state block records equal words. Applying it after a different draw
 * must restore those words and force a new submission. */
static void batch(u32 device)
{
    u32 data=w_alloc(4*20),indices=w_alloc(6),out=w_alloc(4);
    memcpy(w_ptr(indices,6,1),(u16[]){1,2,3},6);
    CHECK(!ZERO(device,5) && !METHOD(device,10,0,0,3,0,0x3f800000,0));
    CHECK(!METHOD(device,20,22,1) && !METHOD(device,20,27,0) && !METHOD(device,20,15,0));
    CHECK(!METHOD(device,20,7,0) && !METHOD(device,37,0,1,1));
    CHECK(!ZERO(device,22) && !METHOD(device,20,15,0) && !METHOD(device,23,out));
    u32 block=rd32(out);
    for (u32 i=0;i<5;++i) {
        for (u32 j=0;j<3;++j) {
            u32 dst=data+(j+1)*20;
            float pos[]={(float)(40+i*80+(j==1 ? 60 : 0)),(float)(40+(j==2 ? 60 : 0)),.5f,1};
            memcpy(w_ptr(dst,16,1),pos,16);
            wr32(dst+16,0xff102030u+i);
        }
        if (i==3) CHECK(!METHOD(device,20,25,1) && !METHOD(device,20,15,1));
        if (i==4) CHECK(!METHOD(device,39,block));
        CHECK(!METHOD(device,20,22,1) && !METHOD(device,37,0,1,1));
        if (i&1) CHECK(!METHOD(device,25,4,0x44,data+20,3,0));
        else CHECK(!METHOD(device,26,4,0x44,data,4,indices,3,0));
    }
    CHECK(!ZERO(device,6) && !METHOD(device,41,block));
    CHECK(ff_read(actual,640,480,0));
    for (u32 i=0;i<5;++i) CHECK(actual[50*640+50+80*i]==(i==3 ? 0 : 0x102030u+i));
}

/* Updating a bound texture in place must submit the earlier triangles
 * first, even though the resource view and all device state stay equal. */
static void update_texture(void)
{
    FFState s;
    ff_defaults(&s,640,480);
    s.rs[22]=1; s.rs[137]=0;
    s.stage[0][1]=2;
    CHECK(ff_begin(w_frames,dx.depth));
    ff_clear(3,0,1,0);
    FFTexture texture={0};
    u32 color=0xff4271c1;
    FFImage image={.width=1,.height=1,.bits=32,.pitch=4,.pixels=(const u8 *)&color,
                   .mask={0xff0000,0xff00,0xff,0xff000000}};
    for (u32 i=0;i<2;++i) {
        float x=40.f+80.f*i;
        float vertices[][4]={{x,40,.5f,1},{x+60,40,.5f,1},{x,100,.5f,1}};
        FFDraw d={.prim=4,.count=3,.fvf=4,.width=640,.height=480,
                  .inputs=vertices,.stride7=16,.texture={&texture}};
        image.generation++;
        CHECK(ff_upload(&texture,&image,1));
        CHECK(ff_draw(&s,&d));
        color=0xff734289;
    }
    CHECK(ff_read(actual,640,480,0));
    CHECK(actual[50*640+50]==0x4271c1 && actual[50*640+130]==0x734289);
    ff_release(&texture);
}

void dx7_stream_test(u32 device)
{
    CHECK(!g_scrub_pick_active);
    draw_formats(0);
    draw_formats(1);
    CHECK(!memcmp(reference,actual,sizeof actual));
    for (u32 k=0;k<48;++k) CHECK(actual[(16+80*(k/8))*640+16+80*(k%8)]);
    batch(device);
    update_texture();
    fprintf(stderr,"DX7 packed formats=48 mixed batch + state block passed\n");
}
