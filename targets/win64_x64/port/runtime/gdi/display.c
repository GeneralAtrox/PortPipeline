#include "w64.h"
u64 w_gdi(Machine *m,const char *name)
{
    if(IS("GetDeviceCaps")){
        switch(U(1)){
        case 8:case 118:return m->d.width?m->d.width:1280;
        case 10:case 117:return m->d.height?m->d.height:720;
        case 12:return 32;
        case 14:return 1;
        case 116:return 60;
        case 88:case 90:return 96;
        default:return 0;
        }
    }
    if(IS("GetDC") && A(0) && A(0)!=0x57000000){
        for(u32 i=0;i<16;i++) if(m->d.windows[i].hwnd==A(0)) return i+1;
    }
    if(IS("CreateWindowExW") || IS("ClientToScreen")) return w_windows(m,name);
    if(IS("GetForegroundWindow")) return m->d.window;
    if(IS("PeekMessageW") || IS("DispatchMessageW") || IS("TranslateMessage") ||
       IS("RegisterClassExW")) return w_messages(m,name);
    if(IS("DefWindowProcW")) return 0;
    if(IS("PostQuitMessage")) return w_messages(m,name);
    if(IS("SetClipboardData")) return 0;
    return 1;
}
