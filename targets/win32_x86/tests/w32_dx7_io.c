#include "w32_fixture.h"
#include "w32_packs.h"

static u32 guid(const u32 data[4])
{
    u32 p=w_alloc(16);
    memcpy(w_ptr(p,16,1),data,16);
    return p;
}

static void controls(u32 out)
{
    u32 root=guid(ARGS(0x9a4cb684,0x11d3236d,0xc0009d8e,0xae44684f));
    u32 dev=guid(ARGS(0x57d7c6bc,0x11d32356,0xc0009d8e,0xae44684f));
    u32 dev2=guid(ARGS(0x5944e682,0x11cfc92e,0x4544c7bf,0x00005453));
    u32 sys=guid(ARGS(0x6f1d2b60,0x11cfd5a0,0x4544c7bf,0x00005453));
    CHECK(!CALL(DirectInputCreateEx,w_base,0x700,root,out,0));
    u32 di=rd32(out);
    CHECK(!METHOD(di,4,4,0,0,1) && !METHOD(di,9,sys,dev,out,0));
    u32 m=rd32(out),fmt=w_alloc(24),array=w_alloc(4096);
    CHECK(!METHOD(m,0,dev2,out) && rd32(out)==m && ZERO(m,2)==1);
    wr32(fmt,24); wr32(fmt+4,16); wr32(fmt+8,2); wr32(fmt+12,20); wr32(fmt+16,11); wr32(fmt+20,array);
    for (u32 i=0;i<11;++i) wr32(array+i*16+4,i<3 ? 4*i : i+9);
    wr32(out,44);
    CHECK(!METHOD(m,3,out) && rd32(out+16)==8);
    CHECK(!METHOD(m,11,fmt) && !METHOD(m,13,1,6) && !ZERO(m,7));
    w_apply(1,0,(u32)-8); w_apply(1,4,12); w_apply(1,12,128);
    CHECK(!METHOD(m,9,20,out) && rd32(out)==(u32)-8 && rd32(out+4)==12 && rd8(out+12)==128);
    CHECK(!METHOD(m,9,20,out) && !rd32(out) && !rd32(out+4));
    CHECK(!ZERO(m,8) && !ZERO(m,2) && !ZERO(di,2));
    CHECK(!CALL(DirectInputCreateA,w_base,0x700,out,0));
    di=rd32(out);
    wr32(sys,0x6f1d2b61);
    CHECK(!METHOD(di,3,sys,out,0));
    u32 key=rd32(out);
    wr32(fmt+12,256); wr32(fmt+16,256);
    for (u32 i=0;i<256;++i) wr32(array+i*16+4,i);
    CHECK(!METHOD(key,11,fmt) && !ZERO(key,7));
    w_apply(0,41,1);
    CHECK(!METHOD(key,9,256,out) && rd8(out+1)==128);
    w_focus(0); CHECK(METHOD(key,9,256,out)==0x8007001eu);
    w_focus(1); CHECK(!ZERO(key,7) && !METHOD(key,9,256,out) && !rd8(out+1));
    CHECK(!ZERO(key,2) && !ZERO(di,2));
}

static void audio(u32 out)
{
    CHECK(CALL(mixerGetNumDevs,0)==1 && !CALL(mixerOpen,out,0,0,0,0));
    u32 m=rd32(out);
    CHECK(!CALL(mixerGetDevCapsA,m,out,48) && rd32(out+44)==1);
    wr32(out,168); wr32(out+4,0);
    CHECK(!CALL(mixerGetLineInfoA,m,out,0) && rd32(out+32)==2);
    wr32(out+8,0);
    CHECK(!CALL(mixerGetLineInfoA,m,out,1) && rd32(out+24)==0x1008);
    wr32(out,24); wr32(out+4,rd32(out+12)); wr32(out+12,1); wr32(out+16,148); wr32(out+20,out+32);
    CHECK(!CALL(mixerGetLineControlsA,m,out,0) && rd32(out+40)==0x50030001);
    wr32(out+4,rd32(out+36)); wr32(out+8,2); wr32(out+16,4); wr32(out+32,1234); wr32(out+36,0);
    CHECK(!CALL(mixerSetControlDetails,m,out,0)); wr32(out+32,0);
    CHECK(!CALL(mixerGetControlDetailsA,m,out,0) && rd32(out+32)==1234);
    CHECK(w_wave_gain(0)==1234 && !w_wave_gain(1));
    CHECK(!CALL(mixerClose,m) && CALL(mciSendCommandA,0,0x803,0x2000,out));
    CHECK(w_export(w_module("dsound"),"#1")==w_export(w_module("dsound"),"DirectSoundCreate"));
    CHECK(!CALL(DirectSoundCreate,0,out,0));
    u32 ds=rd32(out),desc=w_alloc(36),fmt=w_alloc(18);
    wr32(desc,36); wr32(desc+4,0x100e0); wr32(desc+8,2048); wr32(desc+16,fmt);
    wr16(fmt,1); wr16(fmt+2,1); wr32(fmt+4,22050); wr16(fmt+12,2); wr16(fmt+14,16);
    CHECK(!METHOD(ds,3,desc,out,0));
    u32 b=rd32(out);
    CHECK(!METHOD(ds,5,b,out));
    u32 copy=rd32(out);
    CHECK(!METHOD(copy,16,(u32)-800) && !METHOD(copy,17,8000));
    CHECK(!METHOD(copy,12,0,0,1));
    u64 start=w_samples;
    w_advance(10);
    CHECK(!METHOD(copy,4,out,0));
    /* Wall-clock waits can overshoot under load. Check the exact 8 kHz
     * mono cursor for the number of 22.05 kHz frames actually mixed. */
    u64 frames=w_samples-start;
    CHECK(frames>=220 && rd32(out)==2*((frames*8000/22050)%1024));
    CHECK(!METHOD(b,4,out,0) && !rd32(out));
    CHECK(!ZERO(copy,18) && !METHOD(b,11,0,2,out,out+4,0,0,0));
    wr16(rd32(out),0x1234);
    CHECK(!METHOD(b,19,rd32(out),2,0,0) && !ZERO(b,2));
    CHECK(!METHOD(copy,11,0,2,out,out+4,0,0,0) && rd16(rd32(out))==0x1234);
    CHECK(!METHOD(copy,19,rd32(out),2,0,0) && !ZERO(copy,2) && !ZERO(ds,2));
}

void dx7_io_test(void)
{
    u32 out=w_alloc(512);
    controls(out); audio(out);
    u32 dc=CALL(CreateICA,w_string("DISPLAY"),0,0,0);
    CHECK(dc && CALL(GetDeviceCaps,dc,12)==32 && CALL(DeleteDC,dc));
    CHECK(!CALL(AVIFileInit,0));
    wr32(out,42);
    CHECK(CALL(AVIFileOpenA,out,w_string("intro.avi"),32,0) && !rd32(out));
    CHECK(!CALL(ICLocate,0,0,0,0,0) && !CALL(AVIFileExit,0));
    u32 name=w_string("LOCAL:config.qsc");
    u32 file=CALL(CreateFileA,name,0xc0000000,1,0,2,0,0);
    CHECK(file!=UINT32_MAX && CALL(GetFileTime,file,out,out+8,out+16));
    CHECK(!CALL(CompareFileTime,out,out) && CALL(CloseHandle,file) && CALL(DeleteFileA,name));
}
