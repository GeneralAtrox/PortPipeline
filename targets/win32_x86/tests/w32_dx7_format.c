/* Formats, copies, recorded state and the video memory budget on the live
 * D3D7 device of w32_dx7.c. Values are synthetic. */
#include "w32_fixture.h"
#include "d3d_common/ffp.h"
void dx7_format_test(u32 dd,u32 device);

static u32 ddraw,out;

static u32 create(u32 caps,u32 w,u32 h,const u32 format[5],u32 error)
{
    u32 p=w_alloc(124);
    wr32(p,124); wr32(p+4,0x1007); wr32(p+8,h); wr32(p+12,w); wr32(p+72,32); wr32(p+104,caps);
    wr32(p+76,format[0]==0 ? 4u : format[4] ? 65u : 64u);
    if (!format[0]) wr32(p+80,format[1]);
    else for (u32 i=0;i<5;++i) wr32(p+84+4*i,format[i]);
    CHECK(METHOD(ddraw,6,p,out,0)==error);
    return error ? 0 : rd32(out);
}

static u32 lock(u32 s)
{
    wr32(out,124);
    CHECK(!METHOD(s,25,0,out,1,0));
    return rd32(out+36);
}

static const u32 rgb565[]={16,0xf800,0x7e0,31,0},argb4444[]={16,0xf00,0xf0,15,0xf000};

static void rows(void)
{
    static const u32 masks[][4]={{0xf800,0x7e0,31,0},{0x7c00,0x3e0,31,0x8000},{0xf00,0xf0,15,0xf000}};
    static u16 pixels[65536];
    static u32 got[65536];
    for (u32 i=0;i<65536;++i) pixels[i]=(u16)i;
    for (u32 k=0;k<3;++k) {
        FFImage f={.bits=16};
        memcpy(f.mask,masks[k],16);
        ff_unpack_row(&f,(const u8 *)pixels,got,65536);
        for (u32 i=0;i<65536;++i) CHECK(got[i]==ff_unpack(&f,(const u8 *)(pixels+i)));
    }
    FFImage luma={.bits=8,.mask={255,255,255,0}};
    const u8 gray[]={0,127,255};
    ff_unpack_row(&luma,gray,got,3);
    CHECK(got[0]==0xff000000 && got[1]==0xff7f7f7f && got[2]==0xffffffff);
    u32 wide[]={0x12345678,0xff000000,1};
    FFImage x={.bits=32,.mask={0xff0000,0xff00,255,0}};
    ff_unpack_row(&x,(const u8 *)wide,got,3);
    CHECK(got[0]==0xff345678 && got[1]==0xff000000 && got[2]==0xff000001);
    x.mask[3]=0xff000000u;
    ff_unpack_row(&x,(const u8 *)wide,got,3);
    CHECK(!memcmp(got,wide,12));
}

static void compressed(void)
{
    static const u32 dxt1[]={0,0x31545844,0,0,0},dxt3[]={0,0x33545844,0,0,0},dxt9[]={0,0x39545844,0,0,0};
    static const u8 block[]={0x10,0x32,0x54,0x76,0x98,0xba,0xdc,0xfe,0x00,0xf8,0x1f,0x00,0xe4,0xe4,0xe4,0xe4};
    static const u16 colors[]={0xff00,0xf00f,0xfa05,0xf50a};
    create(0x1800,4,4,dxt9,0x80070057u);
    for (u32 k=0;k<2;++k) {
        u32 n=k ? 16 : 8,s=create(0x1800,4,4,k ? dxt3 : dxt1,0),p=lock(s);
        CHECK((rd32(out+4)&0x80000) && rd32(out+16)==n && rd32(out+80)==(k ? dxt3 : dxt1)[1]);
        memcpy(w_ptr(p,n,1),block+(k ? 0 : 8),n);
        CHECK(!METHOD(s,32,0));
        u32 same=create(0x1800,4,4,k ? dxt3 : dxt1,0),plain=create(0x1800,4,4,argb4444,0);
        CHECK(!METHOD(same,5,0,s,0,0,0) && !METHOD(plain,5,0,same,0,0,0));
        CHECK(METHOD(same,5,0,plain,0,0,0));
        p=lock(plain);
        for (u32 i=0;i<16;++i) {
            u32 want=k ? (colors[i&3]&0xfffu)|i<<12 : colors[i&3];
            CHECK(rd16(p+(i/4)*rd32(out+16)+2*(i%4))==want);
        }
        CHECK(!METHOD(plain,32,0) && !ZERO(plain,2) && !ZERO(same,2) && !ZERO(s,2));
    }
}

static void copies(void)
{
    u32 a=create(0x1800,2,4,rgb565,0),b=create(0x1800,2,4,rgb565,0),fx=w_alloc(100),r=w_alloc(32);
    wr32(fx,100); wr32(fx+80,0x1111);
    CHECK(!METHOD(b,5,0,0,0,0x400,fx));
    u32 p=lock(a),pitch=rd32(out+16);
    for (u32 y=0;y<4;++y) for (u32 x=0;x<2;++x) wr16(p+y*pitch+2*x,x ? 0x7e0 : y+1);
    CHECK(!METHOD(a,32,0));
    /* A copy over itself reads every row before it is replaced. */
    u32 rects[]={0,1,2,4,0,0,2,3};
    memcpy(w_ptr(r,32,1),rects,32);
    CHECK(!METHOD(a,5,r,a,r+16,0,0));
    p=lock(a);
    CHECK(rd16(p)==1 && rd16(p+pitch)==1 && rd16(p+2*pitch)==2 && rd16(p+3*pitch)==3);
    CHECK(!METHOD(a,32,0));
    CHECK(METHOD(b,5,0,a,0,0x8000,0)); /* no key yet */
    wr32(r,0x7e0); wr32(r+4,0x7e0);
    CHECK(!METHOD(a,29,8,r) && !METHOD(b,5,0,a,0,0x8000,0));
    p=lock(b);
    CHECK(rd16(p)==1 && rd16(p+2)==0x1111 && rd16(p+3*pitch)==3 && rd16(p+3*pitch+2)==0x1111);
    CHECK(!METHOD(b,32,0) && !ZERO(a,2) && !ZERO(b,2));
}

static void budget(void)
{
    static const u32 xrgb[]={32,0xff0000,0xff00,255,0};
    u32 held[6],before=0,after=0;
    wr32(out,0x4000);
    CHECK(!METHOD(ddraw,23,out,out+4,out+8));
    before=rd32(out+8);
    CHECK(before>80u<<20 && before<96u<<20);
    for (u32 i=0;i<5;++i) held[i]=create(0x5000,2048,2048,xrgb,0);
    create(0x5000,2048,2048,xrgb,0x8876017cu);
    held[5]=create(0x1800,2048,2048,xrgb,0); /* system memory is not video memory */
    for (u32 i=0;i<6;++i) CHECK(!ZERO(held[i],2));
    wr32(out,0x4000);
    CHECK(!METHOD(ddraw,23,out,out+4,out+8));
    after=rd32(out+8);
    CHECK(after==before);
}

static void blocks(u32 device)
{
    u32 t=create(0x1000,4,4,rgb565,0);
    CHECK(!METHOD(device,20,27,0) && !METHOD(device,35,0,0) && METHOD(device,23,out));
    CHECK(!ZERO(device,22) && ZERO(device,22));
    CHECK(!METHOD(device,20,27,1) && !METHOD(device,35,0,t));
    CHECK(!METHOD(device,23,out));
    u32 state=rd32(out);
    /* Recording changes nothing until the block is applied. */
    CHECK(!METHOD(device,21,27,out) && !rd32(out) && !METHOD(device,34,0,out) && !rd32(out));
    CHECK(!METHOD(device,39,state) && !METHOD(device,21,27,out) && rd32(out)==1);
    CHECK(!METHOD(device,34,0,out) && rd32(out)==t);
    ZERO(t,2);
    CHECK(!METHOD(device,20,27,0) && !METHOD(device,35,0,0));
    CHECK(!METHOD(device,40,state) && !METHOD(device,20,27,1) && !METHOD(device,39,state));
    CHECK(!METHOD(device,21,27,out) && !rd32(out) && !METHOD(device,41,state));
    CHECK(METHOD(device,39,state) && !ZERO(t,2));
}

void dx7_format_test(u32 dd,u32 device)
{
    ddraw=dd; out=w_alloc(256);
    rows(); compressed(); copies(); budget(); blocks(device);
}
