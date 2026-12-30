/* Single headless desktop. The shared base owns input and the real window. */
#include "extensions.h"
#include <windows.h>

static void rect(Machine *m,u64 p)
{
    PUT(p,8,0);PUT(p+8,4,m->d.width?m->d.width:1280);PUT(p+12,4,m->d.height?m->d.height:720);
}
/* The same virtual display backs USER32, monitor queries and the guest
   client rectangle. Never enumerate the user's monitors or change modes. */
static u64 display(Machine *m,const char *name)
{
    Device *v=&m->d;
    DWORD width=v->width?v->width:1280,height=v->height?v->height:720;
    if(IS("EnumDisplayDevicesW") || IS("EnumDisplayDevicesA")){
        if(U(1) || !A(2)) return 0;
        if(IS("EnumDisplayDevicesW")){
            DISPLAY_DEVICEW device={0};
            if(GET(A(2),4)<sizeof device) return 0;
            device.cb=sizeof device;
            wcscpy(device.DeviceName,A(0)?L"DISPLAY\\Monitor0":L"DISPLAY");
            wcscpy(device.DeviceString,L"W64 Display");
            device.StateFlags=DISPLAY_DEVICE_ATTACHED_TO_DESKTOP|DISPLAY_DEVICE_PRIMARY_DEVICE;
            memcpy(M(A(2),sizeof device),&device,sizeof device);
        }else{
            DISPLAY_DEVICEA device={0};
            if(GET(A(2),4)<sizeof device) return 0;
            device.cb=sizeof device;
            strcpy(device.DeviceName,A(0)?"DISPLAY\\Monitor0":"DISPLAY");
            strcpy(device.DeviceString,"W64 Display");
            device.StateFlags=DISPLAY_DEVICE_ATTACHED_TO_DESKTOP|DISPLAY_DEVICE_PRIMARY_DEVICE;
            memcpy(M(A(2),sizeof device),&device,sizeof device);
        }
        return 1;
    }
    if(IS("EnumDisplaySettingsW") || IS("EnumDisplaySettingsA")){
        if(!A(2) || (U(1) && U(1)!=ENUM_CURRENT_SETTINGS && U(1)!=ENUM_REGISTRY_SETTINGS)) return 0;
        DWORD fields=DM_BITSPERPEL|DM_PELSWIDTH|DM_PELSHEIGHT|DM_DISPLAYFREQUENCY|DM_POSITION;
        if(IS("EnumDisplaySettingsW")){
            DEVMODEW mode={0};
            if(GET(A(2)+offsetof(DEVMODEW,dmSize),2)<sizeof mode) return 0;
            mode.dmSize=sizeof mode;mode.dmFields=fields;
            mode.dmPelsWidth=width;mode.dmPelsHeight=height;mode.dmBitsPerPel=32;mode.dmDisplayFrequency=60;
            wcscpy((wchar_t *)mode.dmDeviceName,L"DISPLAY");
            memcpy(M(A(2),sizeof mode),&mode,sizeof mode);
        }else{
            DEVMODEA mode={0};
            if(GET(A(2)+offsetof(DEVMODEA,dmSize),2)<sizeof mode) return 0;
            mode.dmSize=sizeof mode;mode.dmFields=fields;
            mode.dmPelsWidth=width;mode.dmPelsHeight=height;mode.dmBitsPerPel=32;mode.dmDisplayFrequency=60;
            strcpy((char *)mode.dmDeviceName,"DISPLAY");
            memcpy(M(A(2),sizeof mode),&mode,sizeof mode);
        }
        return 1;
    }
    if(!A(2)) return 0;
    switch(U(0)){
    case SPI_GETWORKAREA:rect(m,A(2));return 1;
    case SPI_GETMOUSESPEED:PUT(A(2),4,10);return 1;
    case SPI_GETMOUSE:memset(M(A(2),12),0,12);return 1;
    case SPI_GETKEYBOARDDELAY:PUT(A(2),4,1);return 1;
    case SPI_GETKEYBOARDSPEED:PUT(A(2),4,31);return 1;
    default:return 0;
    }
}

/* One id per name for the whole run, from the range Windows reserves. A window
   procedure compares these ids, so two names may never share one or get zero. */
static u64 message_id(Machine *m,int wide)
{
    wchar_t text[256];
    if(!A(0)) return failed(m,87);
    if(wide){
        if(wcslen(w_wide(m,A(0)))>255) return failed(m,87);
        wcscpy(text,w_wide(m,A(0)));
    }else if(!MultiByteToWideChar(1252,0,STR(A(0)),-1,text,256)) return failed(m,87);
    if(!*text) return failed(m,87);
    u64 *names=extension(m,X_MESSAGES,256*sizeof(u64));
    if(!names) return failed(m,8);
    for(u32 i=0;i<256;i++){
        if(!names[i]) names[i]=w_copy(m,text,2*wcslen(text)+2);
        if(!names[i]) return failed(m,8);
        if(!_wcsicmp(w_wide(m,names[i]),text)) return 0xc000+i;
    }
    return failed(m,8);
}

static int bound(int x,int y,int upper){return (x>y)==upper?x:y;}

u64 w_ui(Machine *m,const char *name)
{
    Device *v=&m->d;
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
#ifdef W64_DIALOGS
    if(IS("EndDialog") || IS("GetDlgItem") || IS("DialogBoxIndirectParamW") ||
       IS("DestroyWindow") || IS("DestroyCursor") || IS("DestroyMenu") ||
       IS("GetMenuItemInfoW") || IS("CreatePopupMenu")) return w_dialogs(m,name);
#endif
#ifdef W64_DRAWING
    if(IS("DeleteObject") || IS("SelectObject") || IS("SetPixel")) return w_drawing(m,name);
#endif
    if(!strncmp(name,"EnumDisplayDevices",18) || !strncmp(name,"EnumDisplaySettings",19) ||
       !strncmp(name,"SystemParametersInfo",20)) return display(m,name);
#ifdef W64_PERIPHERALS
    if(IS("ImmGetContext") || IS("ImmReleaseContext") || IS("ImmAssociateContext")) return w_peripherals(m,name);
#endif
#ifdef W64_CONTROLLERS
    if(!strncmp(name,"XInput",6)) return w_input(m,name);
#else
    if(!strncmp(name,"XInput",6)) return 1167;
#endif
    if(IS("GetSystemMetrics")){
        switch(U(0)){
        case 0:case 16:case 78:return v->width?v->width:1280;
        case 1:case 17:case 79:return v->height?v->height:720;
        case 43:case 80:case 81:return 1;
        default:return 0;
        }
    }
    if(IS("GetDeviceGammaRamp") || IS("SetDeviceGammaRamp")){
        /* One virtual display. Never change the host adapter's gamma table. */
        if(!a || !b) return 0;
        u64 p=GET(W_GAMMA,8);
        if(!p){
            p=w_alloc(m,1536);
            if(!p) return 0;
            for(u32 j=0;j<768;j++) PUT(p+2*j,2,(j&255)*257);
            PUT(W_GAMMA,8,p);
        }
        if(IS("SetDeviceGammaRamp")) memmove(M(p,1536),R(b,1536),1536);
        else memmove(M(b,1536),R(p,1536),1536);
        return 1;
    }
    if(IS("IsGUIThread")){
        if(a || v->window || v->wndproc) PUT(m->cpu.gs_base+W_TEB_GUI,1,1);
        return GET(m->cpu.gs_base+W_TEB_GUI,1);
    }
    if(IS("GetClassNameW")) return w_windows(m,name);
    if(IS("IsRectEmpty")) return !a || (s32)GET(a,4)>=(s32)GET(a+8,4) ||
                                      (s32)GET(a+4,4)>=(s32)GET(a+12,4);
    if(IS("GetDesktopWindow")) return 0x57000000;
    if(IS("CreateWindowExA") || IS("DestroyWindow") || IS("IsWindow") || IS("GetWindowPlacement") ||
       IS("SetPropW") || IS("GetPropW") || IS("RemovePropW") || IS("SetWindowPos") || IS("ShowWindow") ||
       IS("IsIconic") || IS("IsZoomed") || IS("SetWindowTextW") || IS("GetWindowTextW") ||
       IS("GetWindowTextLengthW") || IS("GetClassInfoExW") || IS("ScreenToClient") || IS("ToUnicode") ||
       IS("ValidateRect") || IS("GetUpdateRect") || IS("BeginPaint") || IS("EndPaint")) return w_windows(m,name);
    if(IS("SetCapture") || IS("ReleaseCapture")){
        u64 old=GET(v->scratch+W_CAPTURE,8);
        PUT(v->scratch+W_CAPTURE,8,IS("SetCapture")?a:0);
        return IS("SetCapture")?old:1;
    }
    if(IS("SetActiveWindow") || IS("SetForegroundWindow")){
        u64 old=v->window;
        if(a && w_windows(m,"IsWindow")) v->window=a;
        return IS("SetActiveWindow")?old:a && v->window==a;
    }
    if(IS("GetFocus") || IS("SetFocus")) return v->window;
    if(IS("GetClientRect") || IS("GetWindowRect")){
        if(a==0x57000000){rect(m,b);return 1;}
        return w_windows(m,name);
    }
    if(IS("GetClipCursor")){rect(m,a);return 1;}
    if(IS("GetDoubleClickTime")) return 500;
    if(IS("GetWindowThreadProcessId")){if(b) PUT(b,4,1);return 1;}
    if(IS("GetCursorPos") || IS("SetCursorPos")){
        s32 at[2];
        w_client(v,v->window,at); /* The pointer is kept in client units. */
        if(IS("GetCursorPos")){PUT(a,4,v->mouse_x+at[0]);PUT(a+4,4,v->mouse_y+at[1]);}
        else{v->mouse_x=(s32)a-at[0];v->mouse_y=(s32)b-at[1];}
        return 1;
    }
    if(strstr(name,"RawInput") || strstr(name,"WindowLong") || IS("GetDpiForWindow") ||
       IS("AdjustWindowRectEx") || IS("RegisterClassExA") || IS("RegisterClassW") ||
       IS("GetKeyboardState") || strstr(name,"KeyState") ||
       IS("GetMessageW") || IS("GetMessageA") || IS("SendMessageW") || IS("PostMessageW") ||
       IS("PostThreadMessageW") || IS("GetQueueStatus") || IS("CallWindowProcW") ||
       IS("MapVirtualKeyW") || IS("MapVirtualKeyA")) return w_messages(m,name);
    if(!strncmp(name,"RegisterWindowMessage",21)) return message_id(m,name[21]=='W');
    if(IS("GetKeyboardLayout")) return 0x4090409;
    if(IS("GetMessageTime")) return v->ms;
    if(IS("MsgWaitForMultipleObjects")){w_delay(m,d>1000?1:(u32)d);return 258;}
    if(IS("GetMonitorInfoW") || IS("GetMonitorInfoA")){
        if(a!=1){PUT(v->scratch+48,4,ERROR_INVALID_MONITOR_HANDLE);return 0;}
        if(!b || (GET(b,4)!=40 && GET(b,4)!=(IS("GetMonitorInfoW")?104:72))){
            PUT(v->scratch+48,4,87);return 0;
        }
        rect(m,b+4);rect(m,b+20);PUT(b+36,4,1);
        if(IS("GetMonitorInfoW") && GET(b,4)>=104) memcpy(M(b+40,16),L"DISPLAY",16);
        if(IS("GetMonitorInfoA") && GET(b,4)>=72) memcpy(M(b+40,8),"DISPLAY",8);
        return 1;
    }
    if(IS("MonitorFromPoint")) return (b&3) ||
        (U(0)<(v->width?v->width:1280) && (a>>32)<(v->height?v->height:720));
    if(IS("EnumDisplayMonitors")) return w_windows(m,name);
    if(IS("SetRectEmpty")){memset(M(a,16),0,16);return 1;}
    if(IS("PtInRect")){
        s32 x=(s32)b,y=(s32)(b>>32);
        return x>=(s32)GET(a,4) && x<(s32)GET(a+8,4) && y>=(s32)GET(a+4,4) && y<(s32)GET(a+12,4);
    }
    if(IS("IntersectRect")){
        int r[4];
        for(u32 j=0;j<4;j++) r[j]=bound((s32)GET(b+4*j,4),(s32)GET(c+4*j,4),j<2);
        int ok=r[0]<r[2] && r[1]<r[3];
        if(!ok) memset(r,0,16);
        memcpy(M(a,16),r,16);return ok;
    }
    if(IS("MessageBoxW")){if(b) fwprintf(stderr,L"%ls\n",w_wide(m,b));return 1;}
    if(!strncmp(name,"Gdip",4) || !strncmp(name,"Gdiplus",7)) return w_gdiplus(m,name);
    if(IS("UnregisterClassW") || IS("UnregisterClassA")) return w_windows(m,name);
    if(IS("LoadCursorW") || IS("LoadIconW") || IS("DestroyCursor")) return 1;
    if(IS("ChangeDisplaySettingsExW") || IS("DialogBoxIndirectParamW")) return BAD64;
    /* Input method, clipboard, menu and system-wide notification probes fail closed. */
    PUT(v->scratch+48,4,120);
    return 0;
}
