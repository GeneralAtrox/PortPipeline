#include "w32_windows.h"
#include "w32_history.h"
#include "w32_packs.h"
#include "w32_files.h"
#include <ctype.h>

static u32 caret[4],batch[32][7],used,serial;
void w_state_controls(Snapshot *s)
{
    SAVE(caret); SAVE(batch); SAVE(used); SAVE(serial);
}

static u32 scroll(Window *w,WApi api,const u32 *a)
{
    if (!w || a[1]>2) return w_error(87);
    u32 *v=w->scroll[a[1]],p=a[2],old=v[3];
    switch (api) {
    case A_GetScrollPos: return old;
    case A_SetScrollPos: v[3]=p; break;
    case A_GetScrollRange: wr32(p,v[0]); wr32(a[3],v[1]); return 1;
    case A_SetScrollRange: v[0]=p; v[1]=a[3]; break;
    case A_ShowScrollBar: return 1;
    default:
        if (rd32(p)!=28 && rd32(p)!=24) return w_error(87);
        for (u32 i=0;i<5;++i) if ((rd32(p+4)&(i ? 1u<<(i-1) : 1)) && 8+i*4<rd32(p)) {
            if (api==A_GetScrollInfo) wr32(p+8+i*4,v[i]);
            else if (i<4) v[i]=rd32(p+8+i*4);
        }
        if (api==A_GetScrollInfo) return 1;
    }
    s64 hi=(s32)v[1]-(s64)(v[2] ? v[2]-1 : 0);
    if ((s32)v[3]>hi) v[3]=(u32)hi;
    if ((s32)v[3]<(s32)v[0]) v[3]=v[0];
    v[4]=v[3];
    return api==A_SetScrollRange ? 1 : api==A_SetScrollPos ? old : v[3];
}

static u32 child(WApi api,const u32 *a)
{
    u32 item=w_user(A_GetDlgItem,a),args[]={item,a[2],a[3]};
    if (api==A_CheckRadioButton) {
        for (u32 i=0;i<32;++i) {
            Window *w=w_windows+i;
            if (w->hwnd && w->parent==a[0] && w->id>=a[1] && w->id<=a[2])
                w_send_to(w->hwnd,0xf1,w->id==a[3],0);
        }
        return 1;
    }
    if (!item) return 0;
    switch (api) {
    case A_SendDlgItemMessageA: return w_send_to(item,a[2],a[3],a[4]);
    case A_CheckDlgButton: w_send_to(item,0xf1,a[2],0); return 1;
    case A_GetDlgItemTextA: return w_user(A_GetWindowTextA,args);
    case A_SetDlgItemInt: {
        char buf[20];
        if (a[3]) snprintf(buf,sizeof buf,"%d",(s32)a[2]);
        else snprintf(buf,sizeof buf,"%u",a[2]);
        args[1]=w_string(buf); return w_user(A_SetWindowTextA,args);
    }
    default: {
        const char *str=w_lookup_window(item)->title;
        char *end=NULL;
        u32 value=a[3] ? (u32)strtol(str,&end,10) : strtoul(str,&end,10);
        if (a[2]) wr32(a[2],end!=str);
        return value;
    }
    }
}

static u32 map_points(const u32 *a)
{
    u32 tmp=w_thread->cpu.esp-16,from[]={a[0],tmp},to[]={a[1],tmp};
    wr32(tmp,0); wr32(tmp+4,0);
    if (a[0] && !w_user(A_ClientToScreen,from)) return 0;
    if (a[1] && !w_user(A_ScreenToClient,to)) return 0;
    u32 x=rd32(tmp),y=rd32(tmp+4);
    if (a[3]>65536) return w_error(87);
    for (u32 i=0;i<a[3];++i) {
        u32 p=a[2]+8*i; wr32(p,rd32(p)+x); wr32(p+4,rd32(p+4)+y);
    }
    return (x&65535)|(y<<16);
}

u32 w_controls(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2];
    Window *w=p ? w_lookup_window(p) : NULL;
    switch (api) {
    case A_GetWindowInfo: {
        if (!w) return w_error(1400);
        if (!q || rd32(q)!=60) return w_error(87);
        u32 args[]={p,q+20};
        memcpy(w_ptr(q+4,16,1),w->rect,16);
        w_user(A_GetClientRect,args);
        w_user(A_ClientToScreen,args);
        args[1]+=8; w_user(A_ClientToScreen,args);
        wr32(q+36,w->style); wr32(q+40,w->exstyle);
        wr32(q+44,w->hwnd==w_window);
        wr32(q+48,rd32(q+20)-w->rect[0]); wr32(q+52,rd32(q+24)-w->rect[1]);
        wr16(q+56,w->atom); wr16(q+58,0x400);
        return 1;
    }
    case A_SetRect: memcpy(w_ptr(p,16,1),a+1,16); return 1;
    case A_SetRectEmpty: memset(w_ptr(p,16,1),0,16); return 1;
    case A_CopyRect: memmove(w_ptr(p,16,1),w_ptr(q,16,0),16); return 1;
    case A_EqualRect: return !memcmp(w_ptr(p,16,0),w_ptr(q,16,0),16);
    case A_IsRectEmpty: return (u32)IsRectEmpty((RECT *)w_ptr(p,16,0));
    case A_InflateRect: return (u32)InflateRect((RECT *)w_ptr(p,16,1),(int)q,(int)r);
    case A_IntersectRect: return (u32)IntersectRect((RECT *)w_ptr(p,16,1),(RECT *)w_ptr(q,16,0),(RECT *)w_ptr(r,16,0));
    case A_AdjustWindowRectEx: return w_user(A_AdjustWindowRect,a);
    case A_GetDCEx: case A_GetWindowDC: return w_user(A_GetDC,a);
    case A_BringWindowToTop: return w_user(A_SetForegroundWindow,a);
    case A_DefMDIChildProcA: return w_user(A_DefWindowProcA,a);
    case A_DefFrameProcA: { u32 v[]={p,r,a[3],a[4]}; return w_user(A_DefWindowProcA,v); }
    case A_GetClassInfoA: {
        Class *c=w_find_class(q);
        if (!c || (p && p!=c->instance)) return w_error(1411);
        memcpy(w_ptr(r,40,1),c->info,40); return 1;
    }
    case A_GetClassNameA: {
        if (!w || !r) return 0;
        const char *name=w->atom ? w_find_class(w->atom)->name : "#32770";
        strncpy_s((char *)w_ptr(q,r,1),r,name,_TRUNCATE); return (u32)strlen(w_str(q));
    }
    case A_GetWindowTextLengthA: return w ? (u32)strlen(w->title) : 0;
    case A_GetDlgCtrlID: return w ? w->id : 0;
    case A_IsWindow: return w!=NULL;
    case A_IsWindowEnabled: return w && !(w->style&WS_DISABLED);
    case A_IsZoomed: return w && (w->style&WS_MAXIMIZE);
    case A_IsChild:
        for (u32 i=0;i<32 && q;++i) {
            Window *c=w_lookup_window(q);
            if (!c || !c->parent) break;
            if (c->parent==p) return 1;
            q=c->parent;
        }
        return 0;
    case A_SetParent: {
        if (!w || (q && !w_lookup_window(q))) return w_error(1400);
        u32 old=w->parent; w->parent=q; return old;
    }
    case A_EnumChildWindows:
        for (u32 i=0;i<32;++i) {
            u32 args[]={w_windows[i].hwnd,r},check[]={p,args[0],0};
            if (args[0] && w_controls(A_IsChild,check) && !w_callback(q,args,2,0)) return 0;
        }
        return 1;
    case A_WindowFromPoint:
        for (u32 i=32;i>0;--i) {
            Window *v=w_windows+i-1;
            if (v->hwnd && v->visible && p-v->rect[0]<v->rect[2]-v->rect[0] &&
                q-v->rect[1]<v->rect[3]-v->rect[1]) return v->hwnd;
        }
        return 0;
    case A_GetNextDlgGroupItem: case A_GetNextDlgTabItem:
        for (u32 i=0;i<2;++i) {
            u32 args[]={q ? q : p,q ? (r ? 3u : 2u) : 5u};
            u32 next=w_user(A_GetWindow,args);
            if (next) return next;
            q=0;
        }
        return 0;
    case A_GetDialogBaseUnits: return 8|(16<<16);
    case A_MapDialogRect:
        for (u32 i=0;i<4;++i) wr32(q+4*i,rd32(q+4*i)*2);
        return 1;
    case A_MapWindowPoints: return map_points(a);
    case A_SetWindowPlacement:
        if (!w || rd32(q)!=44) return w_error(87);
        memcpy(w->rect,w_ptr(q+28,16,0),16); w->visible=!!rd32(q+8); return 1;
    case A_BeginDeferWindowPos: used=0; return ++serial;
    case A_DeferWindowPos:
        if (!p || p!=serial || used==32) return 0;
        memcpy(batch[used++],a+1,28); return p;
    case A_EndDeferWindowPos:
        if (!p || p!=serial) return 0;
        for (u32 i=0;i<used;++i) if (!w_user(A_SetWindowPos,batch[i])) return 0;
        used=0; return 1;
    case A_RedrawWindow: case A_ScrollWindow: case A_ScrollWindowEx: return w_user(A_InvalidateRect,a);
    case A_GetScrollInfo: case A_GetScrollRange: case A_GetScrollPos: case A_SetScrollInfo:
    case A_SetScrollRange: case A_SetScrollPos: case A_ShowScrollBar: return scroll(w,api,a);
    case A_GetDlgItemInt: case A_GetDlgItemTextA: case A_SetDlgItemInt: case A_CheckDlgButton:
    case A_CheckRadioButton: case A_SendDlgItemMessageA: return child(api,a);
    case A_CreateCaret: caret[0]=p; caret[1]=0; return w!=NULL;
    case A_DestroyCaret: caret[0]=0; return 1;
    case A_ShowCaret: case A_HideCaret: caret[1]=api==A_ShowCaret; return !!caret[0];
    case A_GetCaretPos: memcpy(w_ptr(p,8,1),caret+2,8); return !!caret[0];
    case A_SetCaretPos: caret[2]=p; caret[3]=q; return !!caret[0];
    case A_LoadCursorFromFileA: return w_load_pointer(p,1);
    case A_DestroyCursor: case A_DestroyIcon: return !!p;
    case A_CountClipboardFormats: return w_os_ui(api,a);
    case A_RegisterClipboardFormatA: return w_message(A_RegisterWindowMessageA,a);
    case A_SetMessageQueue: return p>0 && p<=128;
    case A_CharLowerA: case A_CharUpperA:
        if (p<=65535) return (u32)(api==A_CharLowerA ? tolower((u8)p) : toupper((u8)p));
        for (u32 i=0;rd8(p+i);++i) {
            int c=(int)rd8(p+i); wr8(p+i,(u32)(api==A_CharLowerA ? tolower(c) : toupper(c)));
        }
        return p;
    case A_OemToCharA: case A_CharToOemA: {
        u32 n=(u32)strlen(w_str(p))+1;
        char *out=(char *)w_ptr(q,n,1);
        return (u32)(api==A_OemToCharA ? OemToCharBuffA(w_str(p),out,n) : CharToOemBuffA(w_str(p),out,n));
    }
    case A_ReuseDDElParam: return (a[3]&65535)|(a[4]<<16);
    case A_UnpackDDElParam: if (r) wr32(r,q&65535); if (a[3]) wr32(a[3],q>>16); return 1;
    case A_WaitForInputIdle: return UINT32_MAX;
    case A_DrawTextW: case A_DrawTextExA: case A_DrawTextExW:
    case A_DrawEdge: case A_DrawFocusRect: case A_DrawTextA: case A_FillRect: case A_FrameRect:
    case A_GetTabbedTextExtentA: case A_InvertRect: case A_TabbedTextOutA: return w_gdi(api,a);
    default: return 0; /* no DDE peer, popup or help process */
    }
}
