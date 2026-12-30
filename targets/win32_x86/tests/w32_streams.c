#include "w32_fixture.h"
#include "w32_history.h"

static u32 format(void)
{
    u32 p=w_alloc(18);
    wr16(p,1); wr16(p+2,2); wr32(p+4,11025); wr32(p+8,44100);
    wr16(p+12,4); wr16(p+14,16);
    return p;
}

static void primary(u32 fmt)
{
    u32 out=w_alloc(16),caps=w_alloc(96),desc=w_alloc(20);
    CHECK(!CALL(DirectSoundCreate,0,out,0));
    u32 ds=rd32(out);
    wr32(caps,96);
    CHECK(!METHOD(ds,4,caps) && rd32(caps+16)==1 && !(rd32(caps+4)&32));
    CHECK(!METHOD(ds,6,1,3));
    wr32(desc,20); wr32(desc+4,1);
    CHECK(!METHOD(ds,3,desc,out,0));
    u32 b=rd32(out);
    CHECK(!METHOD(b,14,fmt) && !METHOD(ds,6,1,4));
    wr32(caps,20);
    CHECK(!METHOD(b,3,caps) && rd32(caps+8)==65536);
    CHECK(!METHOD(b,11,65532,8,out,out+4,out+8,out+12,0));
    CHECK(rd32(out+4)==4 && rd32(out+12)==4);
    u32 start=rd32(out+8);
    wr32(start,0x1234abcd);
    CHECK(!METHOD(b,19,rd32(out),4,start,4));
    CHECK(!METHOD(b,12,0,0,1));
    w_advance(10);
    CHECK(!METHOD(b,4,out,0));
    CHECK(rd32(out)==w_samples*4 && w_samples>=110 && w_samples<=122);
    CHECK(w_pcm_hash==w_hash(2166136261u,w_ptr(start,(u32)w_samples*4,0),(u32)w_samples*4));
    CHECK(!ZERO(b,18) && !ZERO(b,2) && !ZERO(ds,2));
}

void test_audio(void)
{
    u32 fmt=format();
    primary(fmt);
    u32 samples=CALL(GlobalAlloc,0x42,65536),headers=CALL(GlobalAlloc,0x42,2048);
    u32 data=CALL(GlobalLock,samples),p=CALL(GlobalLock,headers),out=w_alloc(4);
    CHECK(!CALL(waveOutOpen,out,UINT32_MAX,fmt,0,0,0));
    u32 h=rd32(out);
    for (u32 i=0;i<64;++i) {
        u32 hdr=p+i*32;
        wr32(hdr,data+1024*i); wr32(hdr+4,1024);
        memset(w_ptr(data+1024*i,1024,1),(int)i+1,1024);
        CHECK(!CALL(waveOutPrepareHeader,h,hdr,32) && rd32(hdr+16)==2);
    }
    u32 before=w_pcm_hash;
    u64 count=w_samples;
    for (u32 i=0;i<64;++i) {
        u32 hdr=p+i*32;
        CHECK(!CALL(waveOutWrite,h,hdr,32) && rd32(hdr+16)==18);
        if (!i) { before=w_pcm_hash; count=w_samples; }
    }
    CHECK(CALL(waveOutClose,h)==33 && CALL(waveOutUnprepareHeader,h,p,32)==33);
    w_advance(25);
    CHECK(rd32(p+16)==3 && rd32(p+48)==18);
    w_advance(1500);
    u32 expected=w_hash(before,w_ptr(data,65536,0),65536),zero=0;
    CHECK(w_samples-count>=16384);
    for (u64 i=16384;i<w_samples-count;++i) expected=w_hash(expected,&zero,4);
    CHECK(expected==w_pcm_hash);
    for (u32 i=0;i<64;++i) CHECK(rd32(p+i*32+16)==3);
    CHECK(!CALL(waveOutWrite,h,p,32) && !CALL(waveOutReset,h) && rd32(p+16)==3);
    for (u32 i=0;i<64;++i) CHECK(!CALL(waveOutUnprepareHeader,h,p+i*32,32));
    CHECK(!CALL(waveOutClose,h));
    CHECK(!CALL(GlobalUnlock,samples) && !CALL(GlobalUnlock,headers));
    CHECK(!CALL(GlobalFree,samples) && !CALL(GlobalFree,headers));
    fprintf(stderr,"streamed 64 headers pcm=%08x\n",expected);
}

void test_flip(void)
{
    u32 out=w_alloc(16),desc=w_alloc(108),colors=w_alloc(1024);
    CHECK(!CALL(DirectDrawCreate,0,out,0));
    u32 dd=rd32(out);
    CHECK(!METHOD(dd,20,1,17) && !METHOD(dd,21,320,240,8));
    wr32(desc,108); wr32(desc+4,33); wr32(desc+20,1); wr32(desc+104,0x218);
    CHECK(!METHOD(dd,6,desc,out,0));
    u32 front=rd32(out);
    CHECK(!METHOD(front,14,out) && (rd32(out)&0x218)==0x218);
    wr32(out,4);
    CHECK(!METHOD(front,12,out,out+4));
    u32 back=rd32(out+4);
    CHECK(!METHOD(back,14,out) && (rd32(out)&4));
    wr32(desc+8,240); wr32(desc+12,320); wr32(desc+104,0x840);
    CHECK(!METHOD(dd,6,desc,out,0));
    u32 staging=rd32(out);
    wr32(colors+4,255);
    CHECK(!METHOD(dd,5,0x44,colors,out,0));
    u32 pal=rd32(out);
    u32 frames=w_frames;
    CHECK(!METHOD(front,31,pal));
    CHECK(!METHOD(staging,25,0,desc,1,0) && rd32(desc+16)==320);
    wr8(rd32(desc+36),1);
    CHECK(!METHOD(staging,32,0) && !METHOD(back,7,0,0,staging,0,16));
    CHECK(w_frames==frames && !METHOD(front,11,0,1));
    CHECK(w_frames==frames+1 && w_display.pixels[0]==0xff0000 && !w_display.pixels[1]);
    w_focus(0);
    CHECK(METHOD(front,11,0,1)==0x887601c2u);
    w_focus(1);
    CHECK(!ZERO(front,27) && !METHOD(front,11,0,1));
    CHECK(!ZERO(back,2) && !ZERO(front,2) && !ZERO(pal,2) && !ZERO(staging,2) && !ZERO(dd,2));
}
