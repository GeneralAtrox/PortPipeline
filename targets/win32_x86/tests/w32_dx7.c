/* IGI startup and RGB device contract. Only the synthetic PE executes. */
#include "w32_fixture.h"
struct WObject *w_lookup_object(u32 va);
#include "w32_calls.h"
#include "w32_history.h"
#include "scrub_pick.h"
#include "d3d_common/ffp.h"
void dx7_io_test(void);
void dx7_stream_test(u32 device);
void dx7_format_test(u32 dd,u32 device);

static u32 out,dd,d3d,device,primary,back,tnl,dd_iid,d3d_iid,count,modes,formats[5],depth;

static u32 copy(const void *data,u32 n)
{
    u32 p=w_alloc(n);
    memcpy(w_ptr(p,n,1),data,n);
    return p;
}

#define GUID4(...) copy(ARGS(__VA_ARGS__),16)

static u32 dynamic(const char *module,const char *name)
{
    u32 h=CALL(LoadLibraryA,w_string(module));
    u32 address=CALL(GetProcAddress,h,w_string(name));
    CHECK(h && address && address==w_export(h,name));
    return address;
}

static void probe(void)
{
    CHECK(w_imports_count==128);
    for (u32 i=0;i<w_imports_count;++i) {
        const WImport *r=w_imports(i);
        if (!w_export(w_module(r->dll),r->name)) w_fail(r->name,r->slot);
    }
    wr32(out,148);
    CHECK(CALL(GetVersionExA,out) && rd32(out+4)==5 && rd32(out+8)==1);
    CHECK(rd32(out+12)==2600 && rd32(out+16)==2);
    CHECK(test_call(A_GetVersion,NULL)==((rd32(out+12)<<16)|(rd32(out+8)<<8)|rd32(out+4)));
    dynamic("DINPUT.DLL","DirectInputCreateA");
    u32 create=dynamic("ddraw","DirectDrawCreate");
    CHECK(!invoke(create,ARGS(0,out,0),3,0));
    u32 old=rd32(out),desc=w_alloc(108);
    CHECK(!METHOD(old,0,GUID4(0xb3a6f3e0,0x11cf2b43,0xaa00dea2,0x5633b900),out));
    CHECK(!ZERO(rd32(out),2) && !METHOD(old,20,0,8));
    wr32(desc,108); wr32(desc+104,512);
    CHECK(!METHOD(old,6,desc,out,0));
    u32 s=rd32(out);
    CHECK(!METHOD(s,0,GUID4(0xda044e00,0x11d069b2,0xaa00d5a1,0xbbdfb800),out));
    CHECK(ZERO(rd32(out),2)==1);
    CHECK(!METHOD(s,0,GUID4(0x0b2b8630,0x11d0ad35,0x6000a68e,0x5bea9797),out));
    CHECK(ZERO(rd32(out),2)==1 && !ZERO(s,2) && !ZERO(old,2));
    CHECK(!CALL(CoInitialize,0));
    u32 cls=GUID4(0x636b9f10,0x11d10c7d,0x2000b295,0x2174dcaf);
    u32 iid=GUID4(0x6536115a,0x11d27b2d,0x000018ba,0x12ac75f8);
    CHECK(CALL(CoCreateInstance,cls,0,1,iid,out)==0x80040154u && !rd32(out));
    CHECK(!CALL(CoUninitialize,0));
    dd_iid=GUID4(0x15e65ec0,0x11d23b9c,0x60002fb9,0x5bea9797);
    d3d_iid=GUID4(0xf5049e77,0x11d24861,0xa00007a4,0xa82906c9);
    create=dynamic("ddraw","DirectDrawCreateEx");
    CHECK(!invoke(create,ARGS(0,out,dd_iid,0),4,0) && !ZERO(rd32(out),2));
    dynamic("kernel32","IsProcessorFeaturePresent");
    dynamic("user32","MessageBoxA"); dynamic("user32","GetActiveWindow"); dynamic("user32","GetLastActivePopup");
    fprintf(stderr,"128 static, 7 dynamic\n");
}

void xb_fn_00101010(XbCpu *c)
{
    CHECK(rd32(c->esp+16)==123);
    CHECK(!CALL(DirectDrawCreateEx,rd32(c->esp+4),out,dd_iid,0));
    dd=rd32(out);
    CHECK(!METHOD(dd,0,d3d_iid,out));
    d3d=rd32(out);
    wr32(out,380); wr32(out+380,380);
    CHECK(!METHOD(dd,11,out,out+380) && (rd32(out+4)&1));
    CHECK(!METHOD(d3d,3,0x101020,0));
    w_abi(c,0,5);
}

void xb_fn_00101020(XbCpu *c)
{
    u32 desc=rd32(c->esp+12);
    CHECK(rd32(desc+196)==(count ? 0xf5049e78 : 0x84e63de0));
    CHECK(rd16(desc+186)>=2 && rd32(desc+116)&0x400);
    if (count++) tnl=copy(w_ptr(desc+196,16,0),16);
    w_abi(c,1,4);
}

void xb_fn_00101030(XbCpu *c)
{
    u32 p=rd32(c->esp+4);
    CHECK(rd32(p)==124 && rd32(p+84)==16);
    ++modes; w_abi(c,0,2);
}

void xb_fn_00101040(XbCpu *c)
{
    u32 p=rd32(c->esp+4);
    CHECK(rd32(p)==32);
    if (rd32(c->esp+8)) {
        CHECK(rd32(p+4)==0x400);
        if (rd32(p+12)==16) depth=copy(w_ptr(p,32,0),32);
    } else {
        CHECK(rd32(p+4)&64);
        u32 i=rd32(p+12)==32 ? 3+!!rd32(p+28) : rd32(p+28)==0xf000 ? 2 : !!rd32(p+28);
        formats[i]=copy(w_ptr(p,32,0),32);
    }
    w_abi(c,1,2);
}

static u32 surface(u32 caps,u32 w,u32 h,u32 fmt,u32 mips)
{
    u32 p=w_alloc(124);
    wr32(p,124); wr32(p+104,caps); wr32(p+8,h); wr32(p+12,w);
    wr32(p+4,caps&512 ? 33 : 7|(fmt ? 4096u : 0u)|(mips ? 0x20000u : 0u));
    if (caps&512) wr32(p+20,1);
    if (fmt) memcpy(w_ptr(p+72,32,1),w_ptr(fmt,32,0),32);
    if (mips) wr32(p+24,mips);
    CHECK(!METHOD(dd,6,p,out,0));
    return rd32(out);
}

static void setup(void)
{
    CHECK(!CALL(DirectDrawEnumerateExA,0x101010,123,7) && count==2);
    CHECK(!METHOD(dd,8,0,0,0,0x101030) && modes==1);
    CHECK(!METHOD(dd,20,1,0x1011) && !METHOD(dd,21,640,480,32,0,0));
    primary=surface(0x82218,0,0,0,0);
    wr32(out,0x82004);
    CHECK(!METHOD(primary,12,out,out+4));
    back=rd32(out+4);
    CHECK(!METHOD(dd,4,0,out,0));
    u32 clip=rd32(out);
    CHECK(!METHOD(clip,8,0,1) && !METHOD(primary,28,clip) && ZERO(clip,2)==1);
    CHECK(!METHOD(d3d,6,tnl,0x101040,1) && depth);
    u32 z=surface(0x24000,640,480,depth,0);
    CHECK(!METHOD(back,3,z) && ZERO(z,2)==1 && !METHOD(d3d,4,tnl,back,out));
    device=rd32(out);
    CHECK(!METHOD(device,3,out) && rd32(out+196)==0xf5049e78);
    CHECK(!METHOD(device,4,0x101040,0));
    for (u32 i=0;i<5;++i) CHECK(formats[i]);
    CHECK(rd32(formats[0]+16)==0xf800 && rd32(formats[1]+28)==0x8000);
}

static void system_memory(void)
{
    /* Reverse pitch with padding. Alpha survives 1555 -> 8888 conversion. */
    u32 p=w_alloc(124),pixels=w_alloc(12);
    wr32(p,124); wr32(p+4,0x180f); wr32(p+8,2); wr32(p+12,2); wr32(p+16,(u32)-8);
    wr32(p+36,pixels+8); wr32(p+104,0x840);
    memcpy(w_ptr(p+72,32,1),w_ptr(formats[1],32,0),32);
    wr16(pixels+8,0xfc00); wr16(pixels,0x03e0);
    CHECK(!METHOD(dd,6,p,out,0));
    u32 source=rd32(out),dest=surface(0x1800,2,2,formats[4],0);
    CHECK(!METHOD(dest,5,0,source,0,0,0));
    wr32(out,124);
    CHECK(!METHOD(dest,25,0,out,17,0));
    CHECK(rd32(rd32(out+36))==0xffff0000 && rd32(rd32(out+36)+rd32(out+16))==0xff00);
    CHECK(!METHOD(dest,32,0));
    u32 rgb=surface(0x1800,2,2,formats[3],0);
    CHECK(!METHOD(rgb,5,0,dest,0,0,0) && !METHOD(source,5,0,rgb,0,0,0));
    CHECK(rd16(pixels)==0x83e0 && rd16(pixels+8)==0xfc00);
    CHECK(!ZERO(rgb,2) && !ZERO(dest,2) && !ZERO(source,2));
}

static u32 texture(u32 fmt,u32 color)
{
    u32 top=surface(0x401008,2,2,fmt,2);
    wr32(out,0x401000);
    CHECK(!METHOD(top,12,out,out+4));
    u32 mip=rd32(out+4);
    for (u32 i=0;i<2;++i) {
        u32 side=2-i,stage=surface(0x1800,side,side,fmt,0);
        wr32(out,124);
        CHECK(!METHOD(stage,25,0,out,1,0) && rd32(out+12)==side);
        for (u32 y=0;y<side;++y) for (u32 x=0;x<side;++x)
            wr16(rd32(out+36)+y*rd32(out+16)+2*x,color);
        CHECK(!METHOD(stage,32,0) && !METHOD(i ? mip : top,5,0,stage,0,0,0));
        CHECK(!ZERO(stage,2));
    }
    CHECK(!ZERO(mip,2));
    return top;
}

static u32 vb(u32 fmt,u32 n)
{
    wr32(out,16); wr32(out+4,0x10800); wr32(out+8,fmt); wr32(out+12,n);
    CHECK(!METHOD(d3d,5,out,out+16,0));
    return rd32(out+16);
}

static void draw(u32 pc,u32 slot,const u32 *args,u32 n)
{
    XbCpu *c=&w_thread->cpu;
    u32 sp=c->esp;
    for (u32 i=n;i;--i) { c->esp-=4; wr32(c->esp,args[i-1]); }
    c->esp-=4; wr32(c->esp,W_END);
    xb_calli(c,rd32(rd32(device)+4*slot),pc);
    CHECK(!c->eax && c->esp==sp);
}

static void render(void)
{
    u32 red=texture(formats[0],0xf800),green=texture(formats[2],0x80f0),mask=texture(formats[2],0xf8ff);
    u32 transparent=texture(formats[2],0x000f);
    CHECK(!w_frames && !METHOD(device,13,copy(ARGS(0,0,640,480,0,0x3f800000),24)));
    float m[16]={0};
    for (int i=0;i<4;++i) m[5*i]=1;
    u32 matrix=copy(m,64);
    for (u32 i=1;i<=3;++i) CHECK(!METHOD(device,11,i,matrix));
    CHECK(!METHOD(device,12,3,out) && !memcmp(m,w_ptr(out,64,0),64));
    float light[26]={0},material[17]={1,1,1,1};
    light[1]=light[2]=light[3]=.5f; light[18]=-1;
    u32 l=copy(light,104); wr32(l,3);
    CHECK(!METHOD(device,16,copy(material,68)) && !METHOD(device,18,0,l) && !METHOD(device,44,0,1));
    u32 v=vb(0x212,4);
    CHECK(!METHOD(v,3,0x2020,out,out+4) && rd32(out+4)==160);
    float tri[][10]={{-.9f,-.9f,.6f,0,0,1,0,0,0,0},{0,.9f,.6f,0,0,1,.5f,1,.5f,1},{.9f,-.9f,.6f,0,0,1,1,0,1,0}};
    memcpy(w_ptr(rd32(out)+40,120,1),tri,120);
    CHECK(!ZERO(v,4));
    u32 processed=vb(0x244,3);
    CHECK(!METHOD(processed,5,1,0,3,v,1,device,0));
    CHECK(!METHOD(processed,3,16,out,0) && rd32(rd32(out)+12)==0x3f800000);
    CHECK(!ZERO(processed,4) && !ZERO(processed,2));
    u16 indices[]={0,1,2,3};
    u32 index=copy(indices,8),quad=w_alloc(4*28);
    for (u32 i=0;i<4;++i) {
        float xy[]={i&1 ? 380.f : 260.f,i&2 ? 300.f : 180.f,0,1};
        memcpy(w_ptr(quad+i*28,16,1),xy,16); wr32(quad+i*28+16,UINT32_MAX);
    }
    int live=!host_fixed_clock() && !w_trace;
    u32 shifted=copy((u16[]){1,2,3},6);
    u32 large=w_alloc(300*28);
    int rounds=host_arg("--checkpoint-test") ? 67 : 2;
    for (int pass=0;pass<rounds;++pass) {
        if (!w_replaying) g_scrub_arm_next=!live && pass==0;
        CHECK(!ZERO(device,5) && !METHOD(device,10,0,0,3,0,0x3f800000,0));
        CHECK(!METHOD(device,20,22,1) && !METHOD(device,20,7,1) && !METHOD(device,20,137,1));
        CHECK(!METHOD(device,35,0,red) && !METHOD(device,35,1,mask));
        CHECK(!METHOD(device,37,1,1,4) && !METHOD(device,37,1,4,3));
        CHECK(!METHOD(device,37,0,4,2) && !METHOD(device,37,0,1,4));
        CHECK(!METHOD(device,20,27,0) && !METHOD(device,20,15,0));
        if (pass) draw(0x101100,32,ARGS(device,6,v,0,4,shifted,3,0),8);
        else draw(0x101100,32,ARGS(device,4,v,0,4,shifted,3,0),8);
        CHECK(!METHOD(device,35,1,0) && !METHOD(device,37,1,1,1));
        CHECK(!METHOD(device,35,0,transparent) && !METHOD(device,20,15,1));
        CHECK(!METHOD(device,20,25,5) && !METHOD(device,20,24,1));
        draw(0x101110,25,ARGS(device,5,0x144,quad,4,0),6);
        CHECK(!METHOD(device,35,0,green) && !METHOD(device,20,27,1));
        CHECK(!METHOD(device,20,19,5) && !METHOD(device,20,20,6));
        if (pass) draw(0x101120,26,ARGS(device,5,0x144,quad,4,index,4,0),8);
        else draw(0x101120,25,ARGS(device,5,0x144,quad,4,0),6);
        /* The same HUD geometry behind the triangle must fail both depth passes. */
        for (u32 i=0;i<4;++i) wr32(quad+28*i+8,0x3f666666);
        draw(0x101130,25,ARGS(device,5,0x144,quad,4,0),6);
        for (u32 i=0;i<4;++i) wr32(quad+28*i+8,0);
        CHECK(!ZERO(device,6) && w_frames==(u32)pass);
        u32 before=ff_readbacks();
        if (pass) CHECK(!METHOD(primary,5,0,back,0,0x200,0));
        else CHECK(!METHOD(primary,11,0,0));
        CHECK(g_gfx.headless && g_gfx.warp && !g_gfx.swap);
        if (!host_arg("--history-test") && !host_arg("--verify-route")) {
            CHECK(ff_readbacks()==before+(live ? 0u : 1u));
            CHECK(w_gpu_pending()==live);
        }
        if (live) {
            if (!w_gpu_pending()) CHECK(w_hash(2166136261u,w_display.pixels,640*480*4)==0x3b40d5c5);
            continue;
        }
        CHECK(!w_gpu_pending());
        CHECK(w_display.pixels[340*640+320]==0x440000 && w_display.pixels[240*640+320]==0x208800);
        if (pass==59) {
            /* Inspect the restored back buffer before the next Clear. */
            u32 sample[16];
            CHECK(ff_read(sample,4,4,0) && sample[10]==0x208800);
        }
        if (w_replaying && (!w_preview || rounds>2)) continue;
        if (!pass) {
            ScrubHitStack hit;
            CHECK(scrub_pick_probe(320,340,&hit) && hit.count==1 && hit.layer[0].draw_id==1);
            CHECK(scrub_pick_probe(320,240,&hit) && hit.count==2 && hit.layer[0].draw_id==3);
            CHECK(hit.layer[1].draw_id==1 && scrub_pick_draw_info(1)->tex_count==2);
            CHECK(scrub_pick_draw_info(1)->guest_pc==0x101100 && scrub_pick_draw_info(3)->guest_pc==0x101120);
            CHECK(scrub_pick_draw_info(1)->tex[1].mips==2 && scrub_pick_draw_info(1)->tex[1].hash);
            CHECK(!scrub_pick_draw_info(2)->pixel_count && !scrub_pick_draw_info(4)->pixel_count);
            CHECK(hit.layer[0].alpha==136);
            fprintf(stderr,"pick=1,3\n");
            scrub_pick_close();
        } else CHECK(!scrub_pick_has_frame());
    }
    if (live && !host_arg("--history-test")) {
        CHECK(!ff_readbacks());
        fprintf(stderr,"live Flip+Blt readbacks=0\n");
    }
    u32 locks=ff_readbacks();
    wr32(out,124);
    CHECK(!METHOD(back,25,0,out,17,0));
    CHECK(ff_readbacks()==locks+1);
    if (live) {
        w_resolve_display();
        CHECK(w_hash(2166136261u,w_display.pixels,640*480*4)==0x3b40d5c5);
        fprintf(stderr,"resolved live hash=3b40d5c5\n");
    }
    CHECK((rd32(rd32(out+36)+240*rd32(out+16)+320*4)&0xffffff)==0x208800);
    CHECK(!METHOD(back,32,0) && !ZERO(d3d,7));
    if (!live) {
        CHECK(!ZERO(device,5));
        draw(0x101100,25,ARGS(device,6,0x144,large,300,0),6);
        draw(0x101100,31,ARGS(device,4,v,1,3,0),6);
        CHECK(!ZERO(device,6));
    }
    CHECK(!METHOD(device,35,0,0) && !ZERO(v,2) && !ZERO(red,2) && !ZERO(green,2));
    CHECK(!ZERO(mask,2) && !ZERO(transparent,2));
}

void xb_fn_00101000(XbCpu *c)
{
    count=modes=0;
    out=w_alloc(1024);
    probe(); setup(); system_memory(); render();
    if (w_trace && !host_fixed_clock()) dx7_stream_test(device);
    dx7_format_test(dd,device);
    /* The root owns its back buffer: counting it down to nothing leaves it alive. */
    CHECK(!ZERO(device,2));
    for (u32 n=ZERO(back,1);n;--n) ZERO(back,2);
    CHECK(!ZERO(back,2) && w_lookup_object(back) && !ZERO(primary,2) && !w_lookup_object(back));
    /* In the opposite order the last guest reference must remain releasable. */
    primary=surface(0x82218,0,0,0,0);
    wr32(out,0x82004);
    CHECK(!METHOD(primary,12,out,out+4));
    back=rd32(out+4);
    CHECK(!ZERO(primary,2) && w_lookup_object(back));
    CHECK(!ZERO(back,2) && !w_lookup_object(back));
    CHECK(!ZERO(d3d,2) && !ZERO(dd,2));
    dx7_io_test();
    w_abi(c,0,0);
}
