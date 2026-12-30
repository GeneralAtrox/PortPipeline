/* A single 96 DPI, 60 Hz virtual display. No host HWND, adapter or DWM calls. */
#include "extensions.h"
#include <windows.h>
#include <dwmapi.h>

static u64 display(Machine *m,const char *name,u32 width,u32 height)
{
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
    if(IS("DisplayConfigGetDeviceInfo")){
        if(!a || GET(a+16,4)) return ERROR_INVALID_PARAMETER;
        if(GET(a,4)==1 && GET(a+4,4)>=sizeof(DISPLAYCONFIG_SOURCE_DEVICE_NAME)){
            DISPLAYCONFIG_SOURCE_DEVICE_NAME *p=(void *)M(a,sizeof *p);
            wcscpy(p->viewGdiDeviceName,L"DISPLAY");return 0;
        }
        if(GET(a,4)==2 && GET(a+4,4)>=sizeof(DISPLAYCONFIG_TARGET_DEVICE_NAME)){
            DISPLAYCONFIG_TARGET_DEVICE_NAME *p=(void *)M(a,sizeof *p);
            memset((u8 *)p+20,0,sizeof *p-20);
            p->outputTechnology=DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI;
            wcscpy(p->monitorFriendlyDeviceName,L"W64 Display");
            wcscpy(p->monitorDevicePath,L"DISPLAY\\Monitor0");return 0;
        }
        return ERROR_NOT_SUPPORTED;
    }
    u32 mode=U(0)&7;
    if(!b || !c || (mode!=1 && mode!=2 && mode!=4)) return ERROR_INVALID_PARAMETER;
    if(IS("GetDisplayConfigBufferSizes")){PUT(b,4,1);PUT(c,4,2);return 0;}
    u64 e=A(4),top=A(5);
    if(!d || !e || (!!top!=(mode==4))) return ERROR_INVALID_PARAMETER;
    if(!GET(b,4) || GET(d,4)<2) return ERROR_INSUFFICIENT_BUFFER;
    DISPLAYCONFIG_PATH_INFO path={0};
    DISPLAYCONFIG_MODE_INFO modes[2]={0};
    path.flags=DISPLAYCONFIG_PATH_ACTIVE;
    path.sourceInfo.adapterId.LowPart=path.targetInfo.adapterId.LowPart=1;
    path.sourceInfo.statusFlags=path.targetInfo.statusFlags=1;
    path.targetInfo.modeInfoIdx=1;
    path.targetInfo.outputTechnology=DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI;
    path.targetInfo.rotation=DISPLAYCONFIG_ROTATION_IDENTITY;
    path.targetInfo.scaling=DISPLAYCONFIG_SCALING_IDENTITY;
    path.targetInfo.refreshRate.Numerator=60;path.targetInfo.refreshRate.Denominator=1;
    path.targetInfo.scanLineOrdering=DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE;
    path.targetInfo.targetAvailable=TRUE;
    modes[0].adapterId=modes[1].adapterId=path.sourceInfo.adapterId;
    modes[0].infoType=DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE;
    modes[0].sourceMode.width=width;modes[1].infoType=DISPLAYCONFIG_MODE_INFO_TYPE_TARGET;
    modes[0].sourceMode.height=height;modes[0].sourceMode.pixelFormat=DISPLAYCONFIG_PIXELFORMAT_32BPP;
    DISPLAYCONFIG_VIDEO_SIGNAL_INFO *v=&modes[1].targetMode.targetVideoSignalInfo;
    v->activeSize.cx=width;v->activeSize.cy=height;v->totalSize=v->activeSize;
    v->pixelRate=60ull*width*height;v->vSyncFreq=path.targetInfo.refreshRate;
    v->hSyncFreq.Numerator=60*height;v->hSyncFreq.Denominator=1;
    v->scanLineOrdering=path.targetInfo.scanLineOrdering;
    memcpy(M(c,sizeof path),&path,sizeof path);memcpy(M(e,sizeof modes),modes,sizeof modes);
    PUT(b,4,1);PUT(d,4,2); if(top) PUT(top,4,DISPLAYCONFIG_TOPOLOGY_INTERNAL);
    return 0;
}
static u64 wait_messages(Machine *m)
{
    u32 count=U(0),flags=U(4),timeout=U(2);
    u64 handles=A(1),deadline=timeout==INFINITE?BAD64:(u64)m->d.ms+timeout;
    Worker *job=m->working?m->d.jobs+m->working-1:NULL;
    if(count>63 || (count && !handles) || flags>7){PUT(m->d.scratch+48,4,87);return BAD64;}
    if(job && job->deadline){deadline=job->deadline;job->deadline=0;}
    for(;;){
        if((flags&MWMO_ALERTABLE) && w_alert(m)) return WAIT_IO_COMPLETION;
        w_pump_input(m);
        int input=0;
        for(u32 j=0;j<m->d.pending;j++){
            u32 msg=m->d.messages[j].msg;
            u32 mask=msg==WM_INPUT?QS_RAWINPUT:msg>=WM_KEYFIRST && msg<=WM_KEYLAST?QS_KEY:
                msg==WM_MOUSEMOVE?QS_MOUSEMOVE:msg>=WM_MOUSEFIRST && msg<=WM_MOUSELAST?QS_MOUSEBUTTON:
                msg==WM_TIMER?QS_TIMER:msg==WM_PAINT?QS_PAINT:QS_POSTMESSAGE|QS_ALLPOSTMESSAGE;
            if(U(3)&mask){input=1;break;}
        }
        int all=!!(flags&MWMO_WAITALL);
        u32 j=0;
        for(;j<count;j++){
            u64 h=GET(handles+8*j,8);
            if(h<ARENA64 || h>m->d.brk-8){PUT(m->d.scratch+48,4,6);return BAD64;}
            int ready=w_ready(m,h,!all);
            if(!all && ready) return j;
            if(all && !ready) break;
        }
        if(input && j==count){
            if(!all) return count;
            for(j=0;j<count;j++) w_ready(m,GET(handles+8*j,8),1);
            return 0;
        }
        if(m->d.ms>=deadline || m->stopped) return WAIT_TIMEOUT;
        if(job){job->deadline=deadline;m->yielded=3;return WAIT_TIMEOUT;}
        w_block(m);
    }
}
static u64 dwm(Machine *m,const char *name,GuestWindow *w)
{
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("DwmFlush")) return 0;
    if(IS("DwmIsCompositionEnabled")){if(!a) return 0x80070057;PUT(a,4,1);return 0;}
    if(IS("DwmGetCompositionTimingInfo")){
        if(!b || GET(b,4)!=sizeof(DWM_TIMING_INFO)) return 0x80070057;
        DWM_TIMING_INFO t={0};t.cbSize=sizeof t;
        t.rateRefresh.uiNumerator=60;t.rateRefresh.uiDenominator=1;t.rateCompose=t.rateRefresh;
        t.qpcRefreshPeriod=16667;t.cRefresh=(u64)m->d.ms*60/1000;t.qpcVBlank=t.cRefresh*16667;
        t.cFrame=m->d.frames;memcpy(M(b,sizeof t),&t,sizeof t);return 0;
    }
    if(!w || !c || U(3)<4) return 0x80070057;
    if(IS("DwmSetWindowAttribute")) return b==2 || b==20 || b==33?0:0x80070057;
    if(b==9 && U(3)>=16){
        PUT(c,4,w->x);PUT(c+4,4,w->y);PUT(c+8,4,w->x+w->width);PUT(c+12,4,w->y+w->height);return 0;
    }
    if(b==14 || b==1){PUT(c,4,b==1);return 0;}
    return 0x80070057;
}
static GuestWindow *window(Device *d,u64 h)
{
    for(int i=0;h && i<16;i++) if(d->windows[i].hwnd==h) return d->windows+i;
    return NULL;
}
static u64 parent(Machine *m,u64 state,GuestWindow *w)
{
    return w && state?GET(state+16+16*(w-m->d.windows),8):0;
}
static int child(Machine *m,u64 state,u64 root,GuestWindow *w)
{
    for(int i=0;i<16 && w;i++){
        u64 p=parent(m,state,w);
        if(p==root) return 1;
        w=window(&m->d,p);
    }
    return 0;
}
static u64 find_window(Machine *m,u64 state,const char *name)
{
    u64 a=A(0),b=A(1);
    for(int j=15;j>=0;j--){
        GuestWindow *w=m->d.windows+j;
        if(!w->hwnd) continue;
        if(IS("EnumChildWindows")){
            if((!a || child(m,state,a,w)) && b && !w_call(m,b,w->hwnd,A(2),0,0)) return 0;
        }else if(IS("WindowFromPoint")){
            if((w->style&WS_VISIBLE) && !(w->style&WS_DISABLED) &&
                U(0)-w->x<w->width && (u32)(a>>32)-w->y<w->height) return w->hwnd;
        }else if(!parent(m,state,w)){
            wchar_t title[512];
            u64 atom=GET(W_ATOM(j),4);
            if(a && a<=65535 && a!=atom) continue;
            if(a>65535 && (!atom || !MultiByteToWideChar(1252,0,STR(a),-1,title,512) ||
               _wcsicmp(title,w_wide(m,GET(W_CLASS(atom-1)+64,8))))) continue;
            if(!b || (w->title && MultiByteToWideChar(1252,0,STR(b),-1,title,512) &&
                      !_wcsicmp(title,w_wide(m,w->title)))) return w->hwnd;
        }
    }
    return IS("EnumChildWindows");
}
/* Win64 variadic arguments occupy eight-byte slots, including the first
   two parameters after the format. wsprintf is limited to 1024 characters. */
static u64 w_wsprintf(Machine *m,const char *name)
{
    int wide=IS("wsprintfW"),va=IS("wvsprintfA");
    u64 out=A(0),fmt=A(1),args=A(2);
    u32 at=0,j=0,unit=wide?2:1;
    if(!out || !fmt) return 0;
    while(at<1023){
        u32 ch=(u32)GET(fmt,unit);fmt+=unit;
        if(!ch) break;
        if(ch!='%'){PUT(out+unit*at,unit,ch);at++;continue;}
        ch=(u32)GET(fmt,unit);fmt+=unit;
        if(ch=='%'){PUT(out+unit*at,unit,ch);at++;continue;}
        int zero=ch=='0',longarg=0;
        u32 width=0;
        while(ch>='0' && ch<='9'){
            width=width*10+ch-'0';
            if(width>1023) return 0;
            ch=(u32)GET(fmt,unit);fmt+=unit;
        }
        if(ch=='l' || ch=='h' || ch=='I'){
            longarg=ch=='I';
            ch=(u32)GET(fmt,unit);fmt+=unit;
            if(longarg && ch=='6' && GET(fmt,unit)=='4'){fmt+=unit;ch=(u32)GET(fmt,unit);fmt+=unit;}
        }
        u64 val=va?GET(args+8*j,8):A(j+2);j++;
        char buf[40];u32 size;
        int str=ch=='s' || ch=='S',sw=wide^(ch=='S');
        if(str && val) size=(u32)(sw?wcslen(w_wide(m,val)):strlen(STR(val)));
        else{
            if(str){str=0;strcpy(buf,"(null)");}
            else if(ch=='c'){PUT(out+unit*at,unit,val);at++;continue;}
            else if(ch=='d' || ch=='i') snprintf(buf,40,"%lld",longarg?(s64)val:(s32)val);
            else if(ch=='u') snprintf(buf,40,"%llu",longarg?val:(u32)val);
            else if(ch=='x' || ch=='X') snprintf(buf,40,ch=='x'?"%llx":"%llX",longarg?val:(u32)val);
            else if(ch=='p') snprintf(buf,40,"%016llX",val);
            else return 0;
            size=(u32)strlen(buf);
        }
        while(width>size && at<1023){PUT(out+unit*at,unit,zero?'0':' ');at++;width--;}
        for(u32 i=0;i<size && at<1023;i++,at++){
            u64 value=str?GET(val+i*(sw?2:1),sw?2:1):(u8)buf[i];
            PUT(out+unit*at,unit,value);
        }
    }
    PUT(out+at*unit,unit,0);return at;
}
u64 w_display_config(Machine *m,const char *name)
{
    if(IS("GetMouseMovePointsEx")){PUT(m->d.scratch+48,4,1171);return BAD64;}
    if(IS("LoadCursorFromFileA")){PUT(m->d.scratch+48,4,2);return 0;}
    Device *v=&m->d;
    u64 a=A(0),b=A(1),c=A(2),d=A(3),state=GET(v->scratch+W_DPI,8);
    GuestWindow *w=window(v,a);
    u32 width=v->width?v->width:1280,height=v->height?v->height:720;
    if(strstr(name,"DisplayConfig")) return display(m,name,width,height);
    if(!strncmp(name,"Dwm",3)) return dwm(m,name,w);
    if(IS("MsgWaitForMultipleObjectsEx")) return wait_messages(m);
    if(IS("PostThreadMessageA")) return w_messages(m,"PostThreadMessageW");
    if(IS("GetActiveWindow")) return v->window;
    if(IS("GetCapture")) return GET(v->scratch+W_CAPTURE,8);
    if(IS("AllowSetForegroundWindow")) return U(0)==1 || U(0)==UINT32_MAX;
    if(IS("GetProcessWindowStation")) return 0x57001000;
    if(IS("GetThreadDesktop")) return 0x57001001;
    if(IS("GetUserObjectInformationA") || IS("GetUserObjectInformationW")){
        if(a!=0x57001000 && a!=0x57001001) return 0;
        const char *s=b==2?(a&1?"Default":"WinSta0"):(a&1?"Desktop":"WindowStation");
        u32 unit=IS("GetUserObjectInformationW")?2:1,n=(u32)(strlen(s)+1);
        if(A(4)) PUT(A(4),4,n*unit);
        if((b!=2 && b!=3) || !c || d<n*unit){PUT(v->scratch+48,4,122);return 0;}
        for(u32 j=0;j<n;j++) PUT(c+j*unit,unit,s[j]);
        return 1;
    }
    if(IS("WaitForInputIdle")) return a==BAD64?0:BAD64;
    if(IS("EnableNonClientDpiScaling")) return w!=NULL;
    if(IS("SetProcessDpiAwarenessContext")){
        if((s64)a> -1 || (s64)a< -5) return failed(m,87);
        if(state && GET(state,4)) return failed(m,5);
        if(!state){state=w_alloc(m,272);PUT(v->scratch+W_DPI,8,state);}
        if(!state) return failed(m,8);
        PUT(state,4,a==BAD64 || a==BAD64-4?1:a==BAD64-1?2:3);
        return 1;
    }
    if(IS("GetDpiForMonitor")){
        if(a!=1 || b>2 || !c || !d) return 0x80070057;
        PUT(c,4,96);PUT(d,4,96);return 0;
    }
    if(IS("SetProcessDpiAwareness") || IS("SetWindowDisplayAffinity")){
        if(!state){state=w_alloc(m,272);PUT(v->scratch+W_DPI,8,state);}
        if(!state) return IS("SetProcessDpiAwareness")?0x8007000e:0;
        if(IS("SetProcessDpiAwareness")){
            if(U(0)>2) return 0x80070057;
            if(GET(state,4)) return 0x80070005;
            PUT(state,4,U(0)+1);return 0;
        }
        if(!w || (b && b!=1 && b!=17)) return 0;
        PUT(state+24+16*(w-v->windows),4,b);return 1;
    }
    if(IS("GetProcessDpiAwareness")){
        if(!b || (a && a!=BAD64)) return 0x80070057;
        PUT(b,4,state && GET(state,4)?GET(state,4)-1:0);return 0;
    }
    if(IS("MonitorFromRect")){
        if(!a) return 0;
        RECT rect;memcpy(&rect,R(a,16),16);
        return (b&3) || (rect.left<(s32)width && rect.top<(s32)height && rect.right>0 && rect.bottom>0);
    }
    if(IS("DwmEnableBlurBehindWindow")) return !w?0x80070006u:
        !w_try_ptr(m,b,sizeof(DWM_BLURBEHIND),0)?0x80070057u:0x80004001u;
    if(IS("ChangeDisplaySettingsA")){
        if(!a) return 0;
        if(!w_try_ptr(m,a,offsetof(DEVMODEA,dmFields),0)) return (u32)DISP_CHANGE_BADPARAM;
        u32 size=(u32)GET(a+offsetof(DEVMODEA,dmSize),2);
        if(size<offsetof(DEVMODEA,dmDisplayFlags) || !w_try_ptr(m,a,size,0)) return (u32)DISP_CHANGE_BADPARAM;
        DEVMODEA mode={0};
        memcpy(&mode,R(a,size),size<sizeof mode?size:sizeof mode);
        return (!(mode.dmFields&DM_PELSWIDTH) || mode.dmPelsWidth==width) &&
               (!(mode.dmFields&DM_PELSHEIGHT) || mode.dmPelsHeight==height) &&
               (!(mode.dmFields&DM_BITSPERPEL) || mode.dmBitsPerPel==32)?0:(u32)DISP_CHANGE_BADMODE;
    }
    if(IS("ChangeDisplaySettingsW")){
        if(!a) return 0;
        const DEVMODEW *mode=(void *)R(a,sizeof(DEVMODEW));
        return (!(mode->dmFields&DM_PELSWIDTH) || mode->dmPelsWidth==width) &&
               (!(mode->dmFields&DM_PELSHEIGHT) || mode->dmPelsHeight==height)?0:(u32)DISP_CHANGE_BADMODE;
    }
    if(IS("AdjustWindowRectExForDpi")){
        if(!a || !U(4) || U(4)>65535) return 0;
        u32 edge=(b&WS_THICKFRAME)?8:(b&WS_BORDER)?1:0;
        u32 top=edge+((b&WS_CAPTION)==WS_CAPTION?23:0)+(c?19:0);
        edge=(edge*U(4)+48)/96;top=(top*U(4)+48)/96;
        PUT(a,4,GET(a,4)-edge);PUT(a+4,4,GET(a+4,4)-top);
        PUT(a+8,4,GET(a+8,4)+edge);PUT(a+12,4,GET(a+12,4)+edge);return 1;
    }
    if(IS("FindWindowA") || IS("EnumChildWindows") || IS("WindowFromPoint")) return find_window(m,state,name);
    if(IS("MapWindowPoints")){
        s32 from[2],to[2];
        w_client(v,a,from);w_client(v,b,to);
        u32 x=(u32)from[0]-to[0],y=(u32)from[1]-to[1];
        if(!c || d>65536) return 0;
        for(u32 i=0;i<d;i++,c+=8){
            PUT(c,4,GET(c,4)+x);PUT(c+4,4,GET(c+4,4)+y);
        }
        return (x&65535)|(y<<16);
    }
    if(IS("IsChild")) return a && child(m,state,a,window(v,b));
    if(IS("wsprintfA") || IS("wvsprintfA") || IS("wsprintfW")) return w_wsprintf(m,name);
    if(!w) return 0;
    if(IS("GetParent")) return parent(m,state,w);
    if(IS("GetAncestor")){
        if(b==1) return parent(m,state,w);
        for(int i=0;i<16;i++){
            u64 next=parent(m,state,w);
            if(!next) break;
            w=window(v,next);a=next;
        }
        return b==2 || b==3?a:0;
    }
    if(IS("GetWindowDisplayAffinity")){
        if(!b) return 0;
        PUT(b,4,state?GET(state+24+16*(w-v->windows),4):0);return 1;
    }
    if(IS("GetWindowLongA") || IS("SetWindowLongA")) return w_windows(m,name);
    if(IS("IsWindowVisible")) return !!(w->style&WS_VISIBLE);
    if(IS("IsWindowEnabled")) return !(w->style&WS_DISABLED);
    if(IS("RedrawWindow")){w->invalid=!(d&RDW_VALIDATE);return 1;}
    if(IS("SetWindowPlacement")){
        if(!b || GET(b,4)!=sizeof(WINDOWPLACEMENT)) return 0;
        WINDOWPLACEMENT p;memcpy(&p,R(b,sizeof p),sizeof p);
        RECT q=p.rcNormalPosition;
        if(q.right<q.left || q.bottom<q.top) return 0;
        w->x=(u32)q.left;w->y=(u32)q.top;
        w->width=(u32)q.right-w->x;w->height=(u32)q.bottom-w->y;
        m->cpu.rdx=p.showCmd;w_windows(m,"ShowWindow");m->cpu.rdx=b;return 1;
    }
    if(IS("MoveWindow")){
        w->x=U(1);w->y=U(2);w->width=U(3);w->height=U(4);
        if(A(5)) w->invalid=1;
        return 1;
    }
    if(IS("GetClassLongPtrW")){
        u64 atom=GET(W_ATOM(w-v->windows),4);
        if((s32)b==GCW_ATOM) return atom;
        int offset=(s32)b==GCLP_WNDPROC?8:(s32)b==GCLP_HICON?32:
            (s32)b==GCLP_HCURSOR?40:(s32)b==GCLP_HMODULE?24:0;
        return atom && offset?GET(W_CLASS(atom-1)+offset,8):0;
    }
    if(IS("GetWindowInfo")){
        if(!b || GET(b,4)!=sizeof(WINDOWINFO)) return 0;
        WINDOWINFO info={0};info.cbSize=sizeof info;
        w_windows(m,"GetWindowRect");memcpy(&info.rcWindow,R(b,16),16);
        w_windows(m,"GetClientRect");memcpy(&info.rcClient,R(b,16),16);
        s32 at[2];w_client(v,a,at);
        info.rcClient.left=at[0];info.rcClient.top=at[1];
        info.rcClient.right+=at[0];info.rcClient.bottom+=at[1];
        info.dwStyle=w->style;info.dwExStyle=w->exstyle;
        info.dwWindowStatus=v->window==a?1:0;memcpy(M(b,sizeof info),&info,sizeof info);return 1;
    }
    if(IS("SendMessageTimeoutW") || IS("SendMessageTimeoutA")){
        u64 result=w_messages(m,"SendMessageW");
        if(A(6)) PUT(A(6),8,result);
        return 1;
    }
    return 0;
}
