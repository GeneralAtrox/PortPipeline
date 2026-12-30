#include "w32_fixture.h"
#include "w32_calls.h"

void xb_fn_00101000(XbCpu *c)
{
    u32 hwnd=CALL(CreateWindowExA,0,0x80,0,0,0,0,32,32,0,0,0,0);
    CHECK(hwnd && hwnd!=w_window);
    wr32(0x102080,hwnd);
    memset(w_ptr(0x102400,168,1),0xff,168);
    CHECK(!w_callback(0x101100,NULL,0,0));
    for (u32 i=0;i<26;++i) CHECK(!rd32(0x102400+4*i));
    CHECK(rd32(0x102088)==hwnd && rd32(0x10208c)==0xfffffc18);
    CHECK(rd32(0x102090)==250000 && !rd32(0x102094));
    double seconds;
    memcpy(&seconds,w_ptr(0x102098,8,0),8);
    CHECK(seconds==0.025 && rd32(0x1020a0)==w_width && rd32(0x1020a4)==w_height);
    CHECK(rd32(0x102050)==2 && rd32(0x102054)==1);
    u32 event=rd32(0x102084),msg=0x102100,events=rd32(0x102008);
    CHECK(CALL(WaitForSingleObject,event,0)==258);
    CHECK(METHOD(events,8,msg,msg+4,msg+8,0)==0x80004004u);
    CHECK(METHOD(events,8,0,msg+4,msg+8,1)==0x80004003u);
    CHECK(CALL(CoCreateInstance,0,0,1,0x102220,msg)==0x80004003u && !rd32(msg));
    for (u32 i=1;i<=4;++i) {
        if (i==3) {
            CHECK(CALL(WaitForSingleObject,event,50)==0);
            CHECK(CALL(PeekMessageA,msg,hwnd,0x8412,0x8412,1));
            CHECK(rd32(msg)==hwnd && rd32(msg+4)==0x8412 && !rd32(msg+8) && rd32(msg+12)==0xabcdef);
            CHECK(!CALL(PeekMessageA,msg,hwnd,0x8412,0x8412,1));
            CHECK(!w_callback(0x101500,NULL,0,0));
            for (u32 j=26;j<42;++j) CHECK(!rd32(0x102400+4*j));
            CHECK(rd32(0x102040)==1 && !rd32(0x102044) && !rd32(0x102048) && rd32(0x10204c)==1);
            CHECK(!rd32(0x102058) && rd32(0x1020a8)==250000 && !rd32(0x1020ac));
        }
        w_advance(2);
        u32 pixels[16]={i,rd32(0x102040),rd32(0x1020a8),rd32(msg+12),w_ms};
        w_present_dib(0,4,4,(const u8 *)pixels,NULL);
        w_park();
    }
    CHECK(CALL(DestroyWindow,hwnd));
    w_abi(c,0,0);
}
