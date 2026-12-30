#include "w32_fixture.h"
#include "w32_packs.h"
#include "console.h"
#include "w32_history.h"
#include "scrub_pick.h"

static void draw(u32 out)
{
    CHECK(!CALL(DirectDrawCreate,0,out,0));
    u32 d=rd32(out),desc=w_alloc(108),palette=w_alloc(1024);
    CHECK(!METHOD(d,20,1,17) && !METHOD(d,21,640,480,8));
    wr32(desc,108); wr32(desc+104,512);
    CHECK(!METHOD(d,6,desc,out,0));
    u32 primary=rd32(out);
    wr32(desc+104,64); wr32(desc+8,2); wr32(desc+12,3);
    CHECK(!METHOD(d,6,desc,out,0));
    u32 secondary=rd32(out);
    wr8(palette+4,255);
    CHECK(!METHOD(d,5,0x44,palette,out,0));
    u32 pal=rd32(out);
    CHECK(!METHOD(primary,31,pal));
    u32 before=w_frames;
    u32 file=CALL(CreateFileA,w_string("data\\File.Dat"),0x80000000u,1,0,3,0,0);
    CHECK(file!=UINT32_MAX && CALL(SetFilePointer,file,2,0,0)==2);
    CHECK(!METHOD(secondary,25,0,desc,1,0) && rd32(desc+16)==4);
    wr8(rd32(desc+36),1);
    CHECK(!METHOD(secondary,32,0) && w_frames==before);
    CHECK(!METHOD(primary,21,desc+72) && rd32(desc+84)==8);
    CHECK(!METHOD(primary,25,0,desc,1,0));
    u32 pixels=rd32(desc+36);
    CHECK(rd32(desc+16)==640 && rd32(desc+8)==480);
    wr8(pixels,1);
    CHECK(!METHOD(primary,32,pixels) && w_frames==before+1 && w_nonblank==1);
    u8 rgb[6];
    CHECK(console_capture_rgb(rgb,2,1) && rgb[0]==255 && !rgb[1] && !rgb[3]);
    if (host_arg("--bmp") && !w_replaying) CHECK(console_capture_bmp(host_arg("--bmp")));
    CHECK(CALL(ReadFile,file,out+8,1,out,0) && rd32(out)==1 && rd8(out+8)=='c');
    w_advance(4);
    wr32(palette+4,0xff00);
    CHECK(!METHOD(pal,6,0,1,1,palette+4));
    CHECK(console_capture_rgb(rgb,2,1) && rgb[1]==255 && !rgb[0]);
    CHECK(!METHOD(pal,4,0,1,1,out) && rd32(out)==0xff00);
    w_advance(4);
    CHECK(!METHOD(primary,5,0,secondary,0,0,0) && w_frames==before+3);
    CHECK(rd8(pixels)==1 && rd8(pixels+213)==1 && !rd8(pixels+214));
    CHECK(rd8(pixels+239*640)==1 && !rd8(pixels+240*640));
    CHECK(CALL(ReadFile,file,out+8,1,out,0) && rd32(out)==1 && rd8(out+8)=='d');
    CHECK(CALL(CloseHandle,file));
    CHECK(!ZERO(primary,27) && !ZERO(d,19));
    CHECK(ZERO(pal,2)==1 && !ZERO(primary,2) && !ZERO(secondary,2) && !ZERO(d,2));
}

static void input(u32 out)
{
    CHECK(!CALL(DirectInputCreateA,w_base,0x300,out,0));
    u32 d=rd32(out),guid=w_alloc(16),prop=w_alloc(24),records=w_alloc(512);
    for (u32 mouse=0;mouse<=1;++mouse) {
        wr32(guid,0x6f1d2b61-mouse);
        CHECK(!METHOD(d,3,guid,out,0));
        u32 dev=rd32(out);
        wr32(prop,24); wr32(prop+12,mouse ? 16 : 256);
        CHECK(!METHOD(dev,11,prop) && !METHOD(dev,13,1,mouse ? 5 : 6));
        wr32(prop,20); wr32(prop+16,32);
        CHECK(!METHOD(dev,6,1,prop) && !ZERO(dev,7));
        for (u32 i=0;i<33;++i) w_input(mouse,mouse ? 0 : 30,1);
        wr32(out,32);
        CHECK(METHOD(dev,10,16,records,out,0)==1 && rd32(out)==32);
        CHECK(rd32(records)==(mouse ? 0u : 30u) && rd32(records+4)==1);
        CHECK(rd32(records+12)+31==rd32(records+31*16+12));
        if (mouse) CHECK(!METHOD(dev,9,16,records) && rd32(records)==33);
        w_input(mouse,0,2);
        wr32(out,UINT32_MAX);
        CHECK(!METHOD(dev,10,16,0,out,0) && rd32(out)==1);
        CHECK(!METHOD(dev,10,16,records,out,0) && !rd32(out));
        if (mouse) {
            w_apply(1,0,(u32)-7); w_apply(1,4,8); w_apply(1,12,128);
            CHECK(!METHOD(dev,9,16,records) && rd32(records)==(u32)-5 &&
                  rd32(records+4)==8 && rd8(records+12)==128);
        } else {
            w_key(4,1);
            CHECK(!METHOD(dev,9,256,records) && rd8(records+30)==128 && CALL(GetKeyState,'A'));
        }
        w_focus(0);
        CHECK(METHOD(dev,9,mouse ? 16 : 256,records)==0x8007001eu && ZERO(dev,7));
        CHECK(!CALL(GetKeyState,'A'));
        w_focus(1);
        CHECK(!ZERO(dev,7) && !METHOD(dev,9,mouse ? 16 : 256,records) && !rd32(records));
        CHECK(!ZERO(dev,8) && !ZERO(dev,2));
    }
    CHECK(!ZERO(d,2));
}

static void sound(u32 out)
{
    CHECK(!CALL(DirectSoundCreate,0,out,0));
    u32 d=rd32(out),desc=w_alloc(20),fmt=w_alloc(18);
    CHECK(!METHOD(d,6,1,2));
    wr32(desc,20); wr32(desc+4,1);
    CHECK(!METHOD(d,3,desc,out,0));
    u32 primary=rd32(out);
    wr16(fmt,1); wr16(fmt+2,1); wr32(fmt+4,8000); wr32(fmt+8,16000);
    wr16(fmt+12,2); wr16(fmt+14,16);
    CHECK(!METHOD(primary,14,fmt));
    wr32(desc+4,128); wr32(desc+8,1600); wr32(desc+16,fmt);
    CHECK(!METHOD(d,3,desc,out,0));
    u32 b=rd32(out);
    CHECK(!METHOD(b,3,desc) && rd32(desc+8)==1600);
    CHECK(!METHOD(b,11,1590,20,out,out+4,out+8,out+12,0));
    CHECK(rd32(out+4)==10 && rd32(out+12)==10);
    wr16(rd32(out+8),321);
    CHECK(!METHOD(b,19,rd32(out),10,rd32(out+8),10));
    CHECK(!METHOD(b,15,(u32)-200) && !METHOD(b,6,out) && rd32(out)==(u32)-200);
    CHECK(!METHOD(b,13,0) && !METHOD(b,12,0,0,1));
    w_advance(110);
    CHECK(!METHOD(b,4,out,out+4) && rd32(out)==160);
    CHECK(!METHOD(b,9,out) && rd32(out)==5 && !ZERO(b,18) && !ZERO(b,20));
    w_advance(10);
    CHECK(!METHOD(b,4,out,0) && rd32(out)==160);
    CHECK(!ZERO(b,2) && !ZERO(primary,2) && !ZERO(d,2));
    /* Sum unsigned mono and signed stereo at the primary clock. */
    WObject *left=w_create(W_BUFFER,out),*both=w_create(W_BUFFER,out);
    left->audio.channels=1; left->audio.bits=8; left->bytes=1;
    both->audio.channels=2; both->audio.bits=16; both->bytes=4;
    left->data=w_alloc(1); both->data=w_alloc(4);
    wr8(left->data,130); wr16(both->data,32760); wr16(both->data+2,(u32)-1024);
    left->audio.rate=both->audio.rate=1000; left->audio.gain=both->audio.gain=65536;
    left->audio.playing=both->audio.playing=left->audio.loop=both->audio.loop=1;
    w_mix_format(1000,2,16);
    const s16 want[]={32767,-512};
    u32 hash=w_hash(w_pcm_hash,want,sizeof want);
    w_advance(1);
    CHECK(w_pcm_hash==hash && w_samples);
    w_focus(0);
    CHECK(ZERO(left->va,20) && ZERO(both->va,20));
    w_focus(1);
    CHECK(!ZERO(left->va,20) && !ZERO(both->va,20));
    CHECK(!METHOD(left->va,12,0,0,1) && !METHOD(both->va,12,0,0,1));
}

/* Separate synthetic run so extra frames do not change the M1/M2 oracle. */
static void movie(u32 out)
{
    WObject *dd=w_create(W_DD,out);
    u32 desc=w_alloc(108),rect=w_alloc(16);
    CHECK(!METHOD(dd->va,21,640,480,8));
    wr32(desc,108); wr32(desc+104,512);
    CHECK(!METHOD(dd->va,6,desc,out,0));
    WObject *dst=w_object(rd32(out),W_SURFACE);
    CHECK(dst->ddraw.width==640 && dst->ddraw.height==480);
    wr32(desc+104,64); wr32(desc+8,320); wr32(desc+12,432);
    CHECK(!METHOD(dd->va,6,desc,out,0));
    WObject *src=w_object(rd32(out),W_SURFACE);
    memset(w_ptr(src->data,src->bytes,1),9,src->bytes);
    wr32(rect,104); wr32(rect+4,80); wr32(rect+8,536); wr32(rect+12,400);
    CHECK(!METHOD(dst->va,5,rect,src->va,0,0,0));
    for (u32 y=0;y<480;++y) for (u32 x=0;x<640;++x)
        CHECK(rd8(dst->data+y*640+x)==(x>=104 && x<536 && y>=80 && y<400 ? 9u : 0u));
}

static void stream(u32 out)
{
    WObject *b=w_create(W_BUFFER,out);
    b->audio.bits=16; b->audio.channels=2; b->audio.gain=65536; b->audio.rate=22050;
    b->bytes=441*4; b->data=w_alloc(b->bytes);
    w_mix_format(b->audio.rate,2,16);
    CHECK(w_audio_lead(b->audio.rate)==1323);
    for (u32 i=0;i<441;++i) {
        wr16(b->data+i*4,i); wr16(b->data+i*4+2,0u-i);
    }
    CHECK(!METHOD(b->va,12,0,0,1));
    u32 hash=w_pcm_hash;
    u64 samples=w_samples;
    for (u32 i=0;i<50;++i) hash=w_hash(hash,w_ptr(b->data,b->bytes,0),b->bytes);
    w_audio(1000);
    CHECK(w_samples==samples+22050 && hash==w_pcm_hash);
    CHECK(!METHOD(b->va,4,out,out+4) && !rd32(out) && rd32(out+4)==880);
    CHECK(!METHOD(b->va,11,0,888,out,out+4,out+8,out+12,1));
    CHECK(rd32(out)==b->data+880 && rd32(out+4)==884 && rd32(out+8)==b->data && rd32(out+12)==4);
    CHECK(!METHOD(b->va,19,rd32(out),884,b->data,4));
}

/* Real base draw table, opaque ID plane and probe on an offscreen device. */
static void pick(void)
{
    D3D11_TEXTURE2D_DESC d={2133,1600,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},
                            D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET,0,0};
    CHECK(SUCCEEDED(D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_WARP,NULL,0,NULL,0,D3D11_SDK_VERSION,
                                      &g_gfx.dev,NULL,&g_gfx.ctx)));
    g_gfx.frame_w=d.Width; g_gfx.frame_h=d.Height;
    CHECK(SUCCEEDED(ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&g_gfx.frame)));
    for (u32 i=2;i<=3;++i) {
        CHECK(w_scrub_ops.preview_seek(i));
        g_scrub_arm_next=1;
        u64 start=host_ticks(1000000);
        w_present_pick();
        fprintf(stderr,"WARP pick %llu us\n",host_ticks(1000000)-start);
        ScrubHitStack hits;
        CHECK(scrub_pick_probe(0,0,&hits) && hits.count==1 && hits.layer[0].draw_id==1);
        CHECK(hits.have_rgba && hits.rgba[i-2]==255 && hits.rgba[3]==255);
        const ScrubDrawInfo *info=scrub_pick_draw_info(1);
        CHECK(info && info->pixel_count==640*480 && info->tex[0].guest_addr==w_cached.addr);
        CHECK(scrub_pick_select(2132,1599,0,0) && scrub_pick_selected_count()==1);
        CHECK(scrub_pick_overlay(1) && scrub_pick_overlay(0));
        scrub_pick_close();
    }
    ID3D11Texture2D_Release(g_gfx.frame);
    ID3D11DeviceContext_Release(g_gfx.ctx);
    ID3D11Device_Release(g_gfx.dev);
    memset(&g_gfx,0,sizeof g_gfx);
}

void test_wall(XbCpu *c)
{
    /* Headless devices remain off. Exercise the same QPC/tape path as play. */
    if (!w_playback) {
        host_set_fixed_clock(0);
        session_mark("w32clock1");
    }
    w_window=1;
    CHECK(CALL(timeSetEvent,3,1,w_base+0x1010,77,1));
    /* Exclude timer setup from both clocks. Bound the actual QPC window
     * around the first and last observations, even if the test thread
     * is descheduled between a sample and the adjacent assertion. */
    u64 before=host_ticks(1000000);
    w_clock_resume();
    u64 start=host_ticks(1000000),last_poll=start;
    if (!w_replaying && !w_playback) pace_sleep_us(12000);
    u64 last=0;
    for (u32 i=0;i<2048*500;++i) {
        if (i==2048*500-1) last_poll=host_ticks(1000000);
        xb_tick(c,c->esp);
        if (!(i%1024)) {
            u64 stamp=xb_rdtsc();
            CHECK(stamp>=last);
            last=stamp;
        }
    }
    if (!w_replaying && !w_playback) {
        u64 end=host_ticks(1000000);
        u64 minimum=(last_poll-start)/1000,maximum=(end-before)/1000;
        CHECK(w_ms>=10 && w_ms<=maximum+1 && minimum<=w_ms+5 && maximum<450);
    }
    u32 out=w_alloc(32);
    /* Simulate the tail of an advance after a host-pause clock reset.
     * The session replay below rejects an unsigned negative delta. */
    w_clock_resume();
    w_ms+=10;
    for (u32 i=0;i<32;++i) w_advance(0);
    CHECK(CALL(GetKeyState,13));
    stream(out);
    movie(out);
    draw(out);
    if (host_arg("--session-test")) CHECK(session_write(host_arg("--session-test"),"PE32 M2"));
    CHECK(w_image_bytes()<520000);
    CHECK(!w_replaying && !w_preview);
    CHECK(w_scrub_ops.preview_begin());
    start=host_ticks(1000000);
    for (u32 i=0;i<128;++i) CHECK(w_scrub_ops.preview_seek(1+i%4));
    u64 us=host_ticks(1000000)-start;
    CHECK(us<5000*128);
    pick();
    w_scrub_ops.preview_end(0);
    fprintf(stderr,"indexed preview 128 seeks %llu us\n",us);
}

void test_devices(void)
{
    u32 out=w_alloc(32);
    input(out); sound(out); draw(out);
}
