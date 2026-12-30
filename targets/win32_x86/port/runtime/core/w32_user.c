#include "w32_history.h"
#include "w32_loader.h"
u32 w_window,w_proc,w_width=640,w_height=480;

#include "w32_windows.h"
static Class classes[32];
Window w_windows[32];
void w_forget_window(u32 hwnd);
static u32 cursor,focus,capture,clipped,clip[4],counter,screen,colors[32];
static u32 hotkeys[32][4];
void w_state_display(Snapshot *s);
static s32 show;

Window *w_lookup_window(u32 hwnd)
{
    for (u32 i=0;i<32;++i) if (w_windows[i].hwnd==hwnd) return w_windows+i;
    return NULL;
}

Class *w_find_class(u32 name)
{
    for (u32 i=0;i<32;++i) {
        Class *c=classes+i;
        if (name<=65535 ? c->atom==name : c->atom && !_stricmp(c->name,w_str(name))) return c;
    }
    return NULL;
}

static void activate(Window *w)
{
    focus=w_window=w ? w->hwnd : 0;
    w_proc=w ? w->proc : 0;
}

u32 w_send_to(u32 hwnd,u32 msg,u32 wp,u32 lp)
{
    Window *w=hwnd ? w_lookup_window(hwnd) : NULL;
    if (!w) return 0;
    if (!w->proc) {
        if (msg==0xf0) return w->user;
        if (msg==0xf1) w->user=wp;
        return 0;
    }
    w_guard(w->proc,w->generation);
    u32 args[]={hwnd,msg,wp,lp};
    return w_callback(w->proc,args,4,0);
}

u32 w_send(u32 msg,u32 wp,u32 lp) { return w_send_to(w_window,msg,wp,lp); }

static void border(u32 style,u32 *x,u32 *y)
{
    *x=style&0x40000 ? 4 : style&0xc00000 ? 1 : 0;
    *y=*x+((style&0xc00000)==0xc00000 ? 19u : 0u);
}

u32 w_client_origin(u32 hwnd)
{
    Window *w=w_lookup_window(hwnd);
    if (!w || !hwnd) return 0;
    u32 x,y; border(w->style,&x,&y);
    return ((x+w->rect[0])&65535)|((y+w->rect[1])<<16);
}

u32 w_client_point(void)
{
    u32 origin=w_client_origin(capture ? capture : w_window);
    return ((w_x-origin)&65535)|((w_y-(origin>>16))<<16);
}

static u32 axis(u32 value,u32 i)
{
    s32 lo=clipped ? (s32)clip[i] : 0;
    s32 hi=clipped ? (s32)clip[i+2] : (s32)(i ? w_height : w_width);
    return (s32)value<lo ? (u32)lo : (s32)value>=hi ? (u32)hi-1 : value;
}

void w_cursor(u32 x,u32 y) { w_x=axis(x,0); w_y=axis(y,1); }

u32 w_screen_dc(u32 dc)
{
    if (dc==0x60000000) return screen;
    Window *w=w_lookup_window(dc-0x60000000);
    return w && w->hwnd ? w->dc : 0;
}

static u32 create(const u32 *a,int wide)
{
    u32 name=wide && a[1]>65535 ? w_narrow(a[1]) : a[1],old=w_window;
    Class *c=w_find_class(name);
    if (!c && (name==0x80 || (name>65535 && !_stricmp(w_str(name),"Button")))) {
        c=w_find_class(0);
        if (c) *c=(Class){.atom=0x80,.name="Button"};
    }
    Window *w=w_lookup_window(0);
    if (!c || !c->atom || !w) return w_error(1407);
    memset(w,0,sizeof *w);
    w->hwnd=++counter; w->wide=(u32)wide;
    if (a[2]>65535) strncpy_s(w->title,sizeof w->title,w_str(wide ? w_narrow(a[2]) : a[2]),_TRUNCATE);
    w->atom=c->atom; w->proc=c->proc; w->generation=c->generation;
    w->style=a[3]; w->exstyle=a[0]; w->parent=a[8]; w->id=a[9]; w->instance=a[10];
    if (!(a[3]&0x40000000)) w->menu=a[9];
    w->visible=!!(a[3]&0x10000000); w->dirty=1;
    for (u32 i=0;i<2;++i) {
        w->rect[i]=a[4+i]==0x80000000 ? 0 : a[4+i];
        w->rect[i+2]=w->rect[i]+a[6+i];
    }
    if (c->atom==0x80) {
        if (w_trace) fprintf(stderr,"button %u %s style=%08x at %u,%u parent=%u\n",w->id,w->title,w->style,a[4],a[5],w->parent);
        return w->hwnd;
    }
    activate(w);
    u32 cs=w_alloc(48);
    for (u32 i=0;i<12;++i) wr32(cs+4*i,a[11-i]);
    if (!w_send(0x81,0,cs) || w_send(1,0,cs)==UINT32_MAX) {
        w->hwnd=0; activate(old ? w_lookup_window(old) : NULL); return 0;
    }
    w_post(0x1c,1,0); w_post(6,1,0); w_post(7,0,0); w_post(0x20,w->hwnd,1); w_post(15,0,0);
    return w->hwnd;
}

u32 w_dialog_window(u32 parent,u32 id,u32 proc,u32 style,const char *title,u32 coords)
{
    Window *w=w_lookup_window(0);
    if (!w) return w_error(8);
    *w=(Window){.hwnd=++counter,.parent=parent,.id=id,.proc=proc,.generation=w_instance(proc),
        .style=style,.visible=!!(style&0x10000000),.dirty=1};
    strncpy_s(w->title,sizeof w->title,title,_TRUNCATE);
    for (u32 i=0;i<2;++i) {
        w->rect[i]=(u32)(s16)rd16(coords+2*i);
        w->rect[i+2]=w->rect[i]+rd16(coords+4+2*i);
    }
    if (proc) activate(w);
    return w->hwnd;
}

static u32 destroy(Window *w)
{
    if (!w) return w_error(1400);
    u32 hwnd=w->hwnd;
    w_send_to(hwnd,2,0,0); w_send_to(hwnd,0x82,0,0);
    for (u32 i=0;i<32;++i) if (w_windows[i].hwnd && w_windows[i].parent==hwnd && !w_windows[i].proc)
        destroy(w_windows+i);
    w_window_gone(hwnd); w_forget_window(hwnd);
    if (capture==hwnd) capture=clipped=0;
    w->hwnd=0;
    if (w_window==hwnd) {
        activate(NULL);
        for (u32 i=0;i<32;++i) if (w_windows[i].hwnd) { activate(w_windows+i); break; }
    }
    return 1;
}

u32 w_user(WApi api,const u32 *a)
{
    Window *w=a[0] ? w_lookup_window(a[0]) : NULL;
    switch (api) {
    case A_RegisterClassW: case A_RegisterClassExW: case A_RegisterClassA: {
        u32 base=a[0]+(api==A_RegisterClassExW ? 4 : 0),name=rd32(base+36),proc=rd32(base+4);
        if (api!=A_RegisterClassA) { name=w_narrow(name); if (!name) return w_error(87); }
        const char *str=name ? w_str(name) : "";
        if (name && w_find_class(name)) return w_error(1410);
        Class *c=w_find_class(0);
        if (!proc || !c || strlen(str)>=sizeof c->name) return w_error(87);
        c->atom=(u32)(c-classes)+1; c->proc=proc; c->generation=w_instance(proc);
        memcpy(c->info,w_ptr(base,40,0),40);
        c->instance=rd32(base+16);
        strcpy_s(c->name,sizeof c->name,str);
        return c->atom;
    }
    case A_UnregisterClassA: {
        Class *c=w_find_class(a[0]);
        if (!c || !c->atom || c->instance!=a[1]) return w_error(1411);
        for (u32 i=0;i<32;++i) if (w_windows[i].hwnd && w_windows[i].atom==c->atom) return w_error(1412);
        c->atom=0; return 1;
    }
    case A_CreateWindowExW: case A_CreateWindowExA: return create(a,api==A_CreateWindowExW);
    case A_IsWindowUnicode: return w && w->wide;
    case A_DestroyWindow: return destroy(w);
    case A_DefWindowProcW: case A_DefWindowProcA:
        if (a[1]==0x81) return 1;
        if (a[1]==0x10) destroy(w);
        if (w && a[1]==15) w->dirty=0;
        return 0;
    case A_GetForegroundWindow:
    case A_GetActiveWindow: return w_focused ? focus : 0;
    case A_GetLastActivePopup: return w ? a[0] : 0;
    case A_SetForegroundWindow: case A_SetFocus: {
        u32 old=focus;
        if (!w && a[0]) return w_error(1400);
        if (old!=a[0]) {
            w_send_to(old,8,a[0],0);
            if (w) { activate(w); w_send(7,old,0); } else focus=0;
        }
        return api==A_SetFocus ? old : 1;
    }
    case A_IsIconic: return w && (w->style&0x20000000u);
    case A_IsWindowVisible: return w && w->visible;
    case A_ShowWindow: {
        if (!w) return w_error(1400);
        u32 old=w->visible; w->visible=!!a[1];
        if (a[1]==2 || a[1]==6 || a[1]==7 || a[1]==11) w->style|=0x20000000u;
        else if (a[1]==1 || a[1]==3 || a[1]==4 || a[1]==9) w->style&=~0x20000000u;
        if (w->visible) w->style|=0x10000000; else w->style&=~0x10000000u;
        return old;
    }
    case A_GetWindowLongW: case A_SetWindowLongW:
    case A_GetWindowLongA: case A_SetWindowLongA: {
        if (!w) return w_error(1400);
        u32 *field=NULL;
        switch ((s32)a[1]) {
        case -4: field=&w->proc; break;
        case -6: field=&w->instance; break;
        case -8: field=&w->parent; break;
        case -12: field=&w->id; break;
        case -16: field=&w->style; break;
        case -20: field=&w->exstyle; break;
        case -21: field=&w->user; break;
        default: return w_error(1413);
        }
        u32 old=*field;
        if (api==A_SetWindowLongA || api==A_SetWindowLongW) {
            *field=a[2];
            if (field==&w->style) w->visible=!!(*field&0x10000000);
            if (field==&w->proc) {
                w->generation=w_instance(*field);
                if (w_window==w->hwnd) w_proc=*field;
            }
        }
        return old;
    }
    case A_SetWindowPos: {
        if (!w) return w_error(1400);
        for (u32 i=0;i<2;++i) {
            u32 size=(a[6]&1) ? w->rect[i+2]-w->rect[i] : a[4+i];
            if (!(a[6]&2)) w->rect[i]=a[2+i];
            w->rect[i+2]=w->rect[i]+size;
        }
        if (a[6]&0xc0) {
            w->visible=!!(a[6]&0x40);
            w->style=(w->style&~0x10000000u)|(w->visible<<28);
        }
        if (!(a[6]&8)) w->dirty=1;
        return 1;
    }
    case A_InvalidateRect:
        if (!w) return w_error(1400);
        if (!w->dirty && w->hwnd==w_window) w_post(15,0,0);
        w->dirty=1; return 1;
    case A_ScreenToClient: case A_GetClientRect: case A_ClientToScreen: {
        u32 x,y,p=a[1];
        if (!w || !p) return w_error(1400);
        border(w->style,&x,&y);
        if (api==A_ScreenToClient) {
            wr32(p,rd32(p)-w->rect[0]-x); wr32(p+4,rd32(p+4)-w->rect[1]-y);
        } else if (api==A_ClientToScreen) {
            wr32(p,rd32(p)+w->rect[0]+x); wr32(p+4,rd32(p+4)+w->rect[1]+y);
        } else {
            wr32(p,0); wr32(p+4,0);
            wr32(p+8,w->rect[2]-w->rect[0]-2*x);
            wr32(p+12,w->rect[3]-w->rect[1]-x-y);
        }
        return 1;
    }
    case A_BeginPaint: {
        if (!w) return w_error(1400);
        u32 p=a[1],dc=w_user(A_GetDC,a),args[]={a[0],p+8};
        memset(w_ptr(p,64,1),0,64); wr32(p,dc); wr32(p+4,w->dirty);
        w_user(A_GetClientRect,args); w->dirty=0; return dc;
    }
    case A_EndPaint: { u32 args[]={a[0],rd32(a[1])}; return w_user(A_ReleaseDC,args); }
    case A_FindWindowA: {
        Class *c=a[0] ? w_find_class(a[0]) : NULL;
        for (u32 i=0;i<32;++i) if (w_windows[i].hwnd && !w_windows[i].parent &&
            (!a[0] || (c && w_windows[i].atom==c->atom)) &&
            (!a[1] || !_stricmp(w_str(a[1]),w_windows[i].title))) return w_windows[i].hwnd;
        return 0;
    }
    case A_GetTopWindow: case A_GetWindow: {
        if (api==A_GetWindow && !w) return 0;
        if (api==A_GetWindow && a[1]==4) return w->parent;
        u32 parent=api==A_GetTopWindow || a[1]==5 ? a[0] : w->parent;
        u32 mode=api==A_GetTopWindow ? 0 : a[1],result=0;
        for (u32 i=0;i<32;++i) {
            u32 h=w_windows[i].hwnd;
            if (!h || w_windows[i].parent!=parent || (mode==2 && h<=a[0]) || (mode==3 && h>=a[0])) continue;
            if (!result || (mode==1 || mode==3 ? h>result : h<result)) result=h;
        }
        return result;
    }
    case A_GetWindowTextA:
        if (!w || !a[2]) return 0;
        strncpy_s((char *)w_ptr(a[1],a[2],1),a[2],w->title,_TRUNCATE); return (u32)strlen(w_str(a[1]));
    case A_GetClassLongA:
        if (!w || !w->atom) return 0;
        return a[1]==(u32)-24 ? w->proc : a[1]==(u32)-16 ? w->instance : 0;
    case A_GetParent: return w ? w->parent : 0;
    case A_GetDlgItem:
        for (u32 i=0;i<32;++i) if (w_windows[i].hwnd && w_windows[i].parent==a[0] && w_windows[i].id==a[1])
            return w_windows[i].hwnd;
        return 0;
    case A_GetWindowPlacement:
        if (!w || rd32(a[1])!=44) return w_error(87);
        memset(w_ptr(a[1]+4,40,1),0,40); wr32(a[1]+8,w->visible ? ((w->style&0x20000000u) ? 2 : 1) : 0);
        memcpy(w_ptr(a[1]+28,16,1),w->rect,16); return 1;
    case A_ValidateRect: if (!w) return w_error(1400); w->dirty=0; return 1;
    case A_EnableWindow: {
        if (!w) return w_error(1400);
        u32 disabled=!!(w->style&0x08000000u);
        if (a[1]) w->style&=~0x08000000u; else w->style|=0x08000000u;
        return disabled;
    }
    case A_GetWindowRect:
        if (!w) return w_error(1400);
        memcpy(w_ptr(a[1],16,1),w->rect,16); return 1;
    case A_MoveWindow:
        if (!w) return w_error(1400);
        w->rect[0]=a[1]; w->rect[1]=a[2]; w->rect[2]=a[1]+a[3]; w->rect[3]=a[2]+a[4];
        w->dirty=!!a[5];
        w_send_to(a[0],3,0,(a[1]&65535)|(a[2]<<16)); return 1;
    case A_AdjustWindowRect: {
        u32 x,y,p=a[0];
        border(a[1],&x,&y);
        wr32(p,rd32(p)-x); wr32(p+4,rd32(p+4)-y-(a[2] ? 19 : 0));
        wr32(p+8,rd32(p+8)+x); wr32(p+12,rd32(p+12)+x); return 1;
    }
    case A_GetDC: case A_ReleaseDC: {
        if (!w && a[0]) return w_error(1400);
        u32 *refs=w ? &w->dc : &screen,dc=0x60000000+a[0];
        if (api==A_GetDC) { ++*refs; return dc; }
        if (dc!=a[1] || !*refs) return 0;
        --*refs; return 1;
    }
    case A_GetUpdateRect:
        if (a[1]) {
            wr32(a[1],0); wr32(a[1]+4,0); wr32(a[1]+8,w_width); wr32(a[1]+12,w_height);
        }
        return w ? w->dirty : 0;
    case A_UpdateWindow:
        if (w && w->dirty) { w->dirty=0; w_send_to(a[0],15,0,0); }
        return w!=NULL;
    case A_ClipCursor:
        if (a[0]) {
            for (u32 i=0;i<2;++i) if ((s32)rd32(a[0]+4*i)>=(s32)rd32(a[0]+8+4*i)) return w_error(87);
            memcpy(clip,w_ptr(a[0],16,0),16);
        }
        clipped=!!a[0]; w_cursor(w_x,w_y); return 1;
    case A_GetCapture: return capture;
    case A_SetCapture: {
        if (!w) return w_error(1400);
        u32 old=capture; capture=a[0]; return old;
    }
    case A_ReleaseCapture: capture=0; return 1;
    case A_SetCursorPos: w_cursor(a[0],a[1]); return 1;
    case A_GetCursorPos: wr32(a[0],w_x); wr32(a[0]+4,w_y); return 1;
    case A_ShowCursor: show+=a[0] ? 1 : -1; return (u32)show;
    case A_SetCursor: { u32 old=cursor; cursor=a[0]; return old; }
    case A_RegisterHotKey: case A_UnregisterHotKey: {
        u32 *free_key=NULL;
        for (u32 i=0;i<32;++i) {
            u32 *k=hotkeys[i];
            if (!k[3]) { free_key=k; continue; }
            if (api==A_RegisterHotKey && k[2]==a[2] && k[3]==a[3]) return w_error(1409);
            if (api==A_UnregisterHotKey && k[0]==a[0] && k[1]==a[1]) { k[3]=0; return 1; }
        }
        if (api==A_UnregisterHotKey || !free_key || !a[3]) return w_error(87);
        memcpy(free_key,a,16); return 1;
    }
    case A_GetSysColor: return a[0]<32 ? colors[a[0]] : 0;
    case A_SetSysColors:
        if (a[0]>32) return w_error(87);
        for (u32 i=0;i<a[0];++i) {
            u32 key=rd32(a[1]+4*i);
            if (key<32) colors[key]=rd32(a[2]+4*i);
        }
        return 1;
    case A_GetStockObject: return 0x10000+a[0];
    case A_LoadCursorA: return w_load_pointer(a[1],0);
    case A_LoadCursorW: case A_LoadIconW: case A_LoadIconA: return 0x20000+(a[1]&65535);
    case A_SetWindowTextA:
        if (!w) return w_error(1400);
        strncpy_s(w->title,sizeof w->title,a[1] ? w_str(a[1]) : "",_TRUNCATE); return 1;
    case A_wsprintfA: return w_format_ansi(a[0],w_str(a[1]),w_thread->cpu.esp+12);
    default: w_fail("user API",api);
    }
}

u32 w_visible_pointer(void) { return show<0 ? 0 : cursor; }

void w_state_user(Snapshot *s)
{
    w_state_classic(s); w_state_cursor(s); SAVE(cursor);
    SAVE(focus); SAVE(classes); SAVE(w_windows); SAVE(counter); SAVE(screen); SAVE(colors);
    SAVE(hotkeys); w_state_display(s); SAVE(capture); SAVE(clip); SAVE(clipped);
    SAVE(show); SAVE(w_window); SAVE(w_proc); SAVE(w_width); SAVE(w_height);
}
