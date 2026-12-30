#include <windows.h>
#include "w32_windows.h"
#include "w32_threads.h"

static u32 resource_name(u32 p) { return p<=65535 ? p : w_narrow(p); }

static u32 window_text(u32 hwnd,u32 out,u32 cap,int class_name)
{
    Window *w=hwnd ? w_lookup_window(hwnd) : NULL;
    if (!w || (s32)cap<=0 || !out) return 0;
    Class *c=w->atom ? w_find_class(w->atom) : NULL;
    const char *text=class_name ? (c ? c->name : "#32770") : w->title;
    u32 n=(u32)strlen(text);
    if (n>=cap) n=cap-1;
    if (n) MultiByteToWideChar(1252,0,text,(int)n,(WCHAR *)w_ptr(out,2*n,1),(int)n);
    wr16(out+2*n,0); return n;
}

static u32 find_window(u32 parent,u32 after,u32 atom,u32 title,int wide)
{
    if (wide) {
        if (atom) { atom=resource_name(atom); if (!atom) return 0; }
        if (title) { title=w_narrow(title); if (!title) return 0; }
    }
    Class *c=atom ? w_find_class(atom) : NULL;
    for (u32 i=0;i<32;++i) {
        Window *w=w_windows+i;
        if (!w->hwnd || parent!=w->parent) continue;
        if (after) { if (after==w->hwnd) after=0; continue; }
        if (atom && (!c || c->atom!=w->atom)) continue;
        if (!title || !_stricmp(w_str(title),w->title)) return w->hwnd;
    }
    return 0;
}

static u32 monitors(const u32 *a)
{
    if (!a[2]) return w_error(87);
    if (a[0]) return w_error(50); /* DC-relative clip not available */
    u32 rect=w_thread->cpu.esp-64;
    for (u32 i=0;i<4;++i) {
        u32 metric[]={i&1,0,0};
        s32 v=i<2 ? 0 : (s32)w_display_api(A_GetSystemMetrics,metric);
        if (a[1]) {
            s32 clip=(s32)rd32(a[1]+4*i);
            if (i<2 ? clip>v : clip<v) v=clip;
        }
        wr32(rect+4*i,(u32)v);
    }
    if ((s32)rd32(rect)>=(s32)rd32(rect+8) || (s32)rd32(rect+4)>=(s32)rd32(rect+12)) return 1;
    u32 args[]={1,0,rect,a[3]};
    /* Keep the callback's stack below the RECT. */
    u32 sp=w_thread->cpu.esp;
    w_thread->cpu.esp=rect;
    u32 result=w_callback(a[2],args,4,0);
    w_thread->cpu.esp=sp; return result;
}

static u32 message_wait(const u32 *a)
{
    u32 start=w_ms,count=a[0],mask=a[3],flags=a[4];
    if (count>63 || flags>7) { w_error(87); return UINT32_MAX; }
    int all=flags&1;
    for (;;) {
        u32 status=w_message(A_GetQueueStatus,&mask);
        int signaled=!!((flags&4 ? status>>16 : status)&mask);
        if (count && (!all || signaled)) {
            u32 args[]={count,a[1],(u32)all,0};
            u32 result=w_extended(A_WaitForMultipleObjects,args);
            if (result!=258) return result;
        }
        if (signaled && (!count || !all)) return count;
        if (w_ms-start>=a[2]) return 258;
        w_wait();
    }
}

u32 w_window_api(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2];
    Window *w=p ? w_lookup_window(p) : NULL;
    switch (api) {
    case A_UnregisterClassW: {
        u32 args[]={resource_name(p),q};
        return args[0] ? w_user(A_UnregisterClassA,args) : w_error(1411);
    }
    case A_GetClassInfoW: case A_GetClassInfoExW: {
        int ex=api==A_GetClassInfoExW;
        if (!r || (ex && rd32(r)!=48)) return w_error(87);
        u32 args[]={p,resource_name(q),ex ? r+4 : r};
        if (!args[1] || !w_controls(A_GetClassInfoA,args)) return 0;
        wr32(args[2]+36,q);
        if (ex) wr32(r+44,0);
        return 1;
    }
    case A_GetClassLongW: return w_user(A_GetClassLongA,a);
    case A_FindWindowW: return find_window(0,0,p,q,1);
    case A_FindWindowExA: case A_FindWindowExW: return find_window(p,q,r,a[3],api==A_FindWindowExW);
    case A_GetClassNameW: case A_GetWindowTextW: return window_text(p,q,r,api==A_GetClassNameW);
    case A_GetWindowTextLengthW: return w_controls(A_GetWindowTextLengthA,a);
    case A_GetDlgItemTextW: return window_text(w_user(A_GetDlgItem,a),r,a[3],0);
    case A_SetWindowTextW: case A_SetDlgItemTextW: {
        u32 text=api==A_SetDlgItemTextW ? r : q;
        u32 args[]={api==A_SetDlgItemTextW ? w_user(A_GetDlgItem,a) : p,text ? w_narrow(text) : 0};
        return args[0] && (!text || args[1]) ? w_user(A_SetWindowTextA,args) : 0;
    }
    case A_PostMessageW: return w_message(A_PostMessageA,a);
    case A_GetMessageW: return w_message(A_GetMessageA,a);
    case A_GetMessageExtraInfo: return 0; /* no injected mouse or keyboard events */
    case A_CallWindowProcW: return w_extended(A_CallWindowProcA,a);
    case A_IsDialogMessageW: return w_controls(A_IsDialogMessageA,a);
    case A_SendDlgItemMessageW: return w_controls(A_SendDlgItemMessageA,a);
    case A_SendNotifyMessageW: case A_SendMessageTimeoutA: case A_SendMessageTimeoutW: {
        if (!w) return w_error(1400);
        u32 result=w_send_to(p,q,r,a[3]);
        if (api!=A_SendNotifyMessageW && a[6]) wr32(a[6],result);
        return 1;
    }
    case A_DefFrameProcW: return w_controls(A_DefFrameProcA,a);
    case A_DefMDIChildProcW: return w_controls(A_DefMDIChildProcA,a);
    case A_LoadImageW: case A_LoadBitmapW: {
        u32 args[]={p,resource_name(q),r,a[3],a[4],a[5]};
        if (q && !args[1]) return w_error(87);
        return api==A_LoadImageW ? w_desktop(A_LoadImageA,args) : w_extended(A_LoadBitmapA,args);
    }
    case A_GetAncestor:
        if (!w || !q || q>3) return 0;
        if (q==1) return w->parent;
        for (u32 i=0;i<32 && w->parent;++i) {
            w=w_lookup_window(w->parent);
            if (!w) return 0;
        }
        return w->hwnd;
    case A_EnumThreadWindows:
        if (!q || p!=w_thread->tid) return 0;
        for (u32 i=0;i<32;++i) if (w_windows[i].hwnd && !w_windows[i].parent) {
            u32 args[]={w_windows[i].hwnd,r};
            if (!w_callback(q,args,2,0)) return 0;
        }
        return 1;
    case A_EnumDisplayMonitors: return monitors(a);
    case A_MsgWaitForMultipleObjectsEx: return message_wait(a);
    case A_GetDpiForWindow: return w ? 96 : 0;
    case A_GetDpiForSystem: return 96;
    case A_ExitWindowsEx: return w_error(1314); /* no guest shutdown privilege */
    default: return w_error(87);
    }
}
