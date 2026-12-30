/* Legacy desktop services. Keep all windows, identity and helper state guest-local. */
#include "w32_windows.h"
#include "w32_loader.h"
#include "w32_history.h"
#include "w32_packs.h"
#include <windows.h>

static u32 viewer,serial;
static u32 created_contexts[32],composition[32][7];
int w_attached_context(u32 x);

void w_state_desktop(Snapshot *s)
{
    SAVE(created_contexts); SAVE(composition);
    SAVE(viewer); SAVE(serial);
}

static u32 name(WApi api,u32 p,u32 size)
{
    int computer=api==A_GetComputerNameA || api==A_GetComputerNameW;
    const char *text=computer ? "LOCALHOST" : "Player";
    u32 n=(u32)strlen(text)+1;
    if (!size) return w_error(87);
    if (!p || rd32(size)<n) { wr32(size,n); return w_error(computer ? 111 : 122); }
    if (api==A_GetUserNameW || api==A_GetComputerNameW) for (u32 i=0;i<n;++i) wr16(p+2*i,(u8)text[i]);
    else memcpy(w_ptr(p,n,1),text,n);
    wr32(size,n-(u32)computer); return 1;
}

static u32 guid_text(u32 p,u32 out)
{
    if (!out || !p) return 0x80070057u;
    char text[39];
    snprintf(text,sizeof text,"{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
        rd32(p),rd16(p+4),rd16(p+6),rd8(p+8),rd8(p+9),rd8(p+10),rd8(p+11),
        rd8(p+12),rd8(p+13),rd8(p+14),rd8(p+15));
    u32 bytes=78,ptr=w_ole(A_CoTaskMemAlloc,&bytes);
    wr32(out,ptr);
    if (!ptr) return 0x8007000eu;
    for (u32 i=0;i<39;++i) wr16(ptr+2*i,(u8)text[i]);
    return 0;
}

u32 w_desktop(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2];
    switch (api) {
    case A_ImmCreateContext:
        for (u32 i=0;i<32;++i) if (!created_contexts[i]) {
            memset(composition[i],0,sizeof composition[i]);
            return created_contexts[i]=0x5b000001+i;
        }
        return w_error(8);
    case A_ImmDestroyContext: case A_ImmSetCompositionWindow: {
        u32 id=p-0x5b000001;
        if (id>=32 || created_contexts[id]!=p) return w_error(6);
        if (api==A_ImmSetCompositionWindow) {
            if (!q) return w_error(87);
            memcpy(composition[id],w_ptr(q,28,0),28); return 1;
        }
        if (w_attached_context(p)) return w_error(170);
        created_contexts[id]=0; return 1;
    }
    case A_ImmGetDescriptionA: case A_ImmGetProperty: return 0;
    case A_ImmSetCompositionStringA: return w_error(120);
    case A_GetUserNameA: case A_GetUserNameW: case A_GetComputerNameW: case A_GetComputerNameA: return name(api,p,q);
    case A_InitCommonControlsEx: return p && rd32(p)==8;
    case A_StringFromCLSID: return guid_text(p,q);
    case A_CoCreateGuid:
        if (!p) return 0x80070057u;
        /* Stable process-local identifiers across replay. */
        wr32(p,++serial); wr32(p+4,0x40000000u|(w_ms&65535));
        wr32(p+8,0x80); wr32(p+12,w_thread->tid); return 0;
    case A_UnionRect: case A_SubtractRect: {
        RECT dst,b,c;
        memcpy(&b,w_ptr(q,16,0),16); memcpy(&c,w_ptr(r,16,0),16);
        BOOL ok=api==A_UnionRect ? UnionRect(&dst,&b,&c) : SubtractRect(&dst,&b,&c);
        memcpy(w_ptr(p,16,1),&dst,16); return (u32)ok;
    }
    case A_GetSysColorBrush: return p<31 ? p+1 : 0;
    case A_GetKeyboardLayoutList: if (p && q) wr32(q,0x04090409); return 1;
    case A_GetKeyNameTextA: case A_GetKeyNameTextW: {
        if (!q || !r || r>4096) return 0;
        return api==A_GetKeyNameTextA ? (u32)GetKeyNameTextA((LONG)p,(char *)w_ptr(q,r,1),(int)r) :
            (u32)GetKeyNameTextW((LONG)p,(WCHAR *)w_ptr(q,2*r,1),(int)r);
    }
    case A_LoadImageA:
        if (r==IMAGE_CURSOR && (a[5]&LR_LOADFROMFILE)) return w_load_pointer(q,1);
        if (r==IMAGE_CURSOR || r==IMAGE_ICON) return w_user(r==IMAGE_ICON ? A_LoadIconA : A_LoadCursorA,a);
        if (r==IMAGE_BITMAP && (a[5]&LR_LOADFROMFILE)) return w_load_bitmap(q,a[3],a[4],a[5]);
        return w_error(120);
    case A_EnumWindows:
        if (!p) return w_error(87);
        for (u32 i=0;i<32;++i) if (w_windows[i].hwnd && !w_windows[i].parent) {
            u32 args[]={w_windows[i].hwnd,q};
            if (!w_callback(p,args,2,0)) return 0;
        }
        return 1;
    case A_WindowFromDC:
        for (u32 i=0;p && i<32;++i) if (w_windows[i].dc==p) return w_windows[i].hwnd;
        return 0;
    case A_ChildWindowFromPoint: case A_ChildWindowFromPointEx:
        if (!w_lookup_window(p)) return 0;
        for (u32 i=0;i<32;++i) {
            Window *child=w_windows+i;
            if (child->hwnd && child->parent==p && (api!=A_ChildWindowFromPointEx ||
                !(a[3]&1) || child->visible) && (s32)q>=(s32)child->rect[0] && (s32)r>=(s32)child->rect[1] &&
                (s32)q<(s32)child->rect[2] && (s32)r<(s32)child->rect[3]) return child->hwnd;
        }
        return p;
    case A_InvalidateRgn: case A_ValidateRgn: case A_SetWindowContextHelpId: case A_GetWindowContextHelpId: {
        Window *win=w_lookup_window(p);
        if (!win) return 0;
        if (api==A_GetWindowContextHelpId) return win->help;
        if (api==A_SetWindowContextHelpId) win->help=q;
        else win->dirty=api==A_InvalidateRgn;
        return 1;
    }
    case A_SendNotifyMessageA:
        if (!w_lookup_window(p)) return 0;
        w_send_to(p,q,r,a[3]); return 1;
    case A_OpenIcon: case A_CloseWindow: {
        u32 show[]={p,api==A_OpenIcon ? SW_RESTORE : SW_MINIMIZE};
        if (!w_lookup_window(p)) return 0;
        w_user(A_ShowWindow,show); return 1;
    }
    case A_SetClipboardViewer: { u32 old=viewer; viewer=p; return old; }
    case A_ChangeClipboardChain: if (viewer==p) viewer=q; return 1;
    case A_GetClipboardViewer: return viewer;
    case A_FreeResource: return 0;
    case A_OpenProcess: return w_error(5);
    case A_ClearCommError: case A_EscapeCommFunction: case A_GetCommState: case A_SetCommMask:
    case A_SetCommState: case A_SetCommTimeouts: case A_PurgeComm: case A_SetupComm: return w_error(6);
    default: return w_error(120); /* no symbol engine, image lists or shell dialogs */
    }
}
