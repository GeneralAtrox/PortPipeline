/* Win32 calls the window procedure before CreateWindowEx returns. Games keep
   their own object there, and take the window as theirs only once it is active. */
#include "window_events.h"
#include <windows.h>

static u64 tell(Machine *m,u64 hwnd,u32 msg,u64 w,u64 l)
{
    u64 proc=w_proc(&m->d,hwnd);
    return proc?w_call(m,proc,hwnd,msg,w,l):0;
}
static const GuestWindow *find(const Device *d,u64 hwnd)
{
    for(u32 i=0;i<16;i++) if(hwnd && d->windows[i].hwnd==hwnd) return d->windows+i;
    return NULL;
}
int w_window_made(Machine *m,u64 hwnd,const WindowArgs *a)
{
    const GuestWindow *w=find(&m->d,hwnd);
    if(!w || !w->proc) return 1;
    u64 at=w_alloc(m,sizeof(CREATESTRUCTW));
    if(!at) return 0;
    CREATESTRUCTW c={0};
    c.lpCreateParams=(void *)a->param;c.hInstance=(HINSTANCE)a->instance;
    c.hMenu=(HMENU)a->menu;c.hwndParent=(HWND)a->parent;
    c.x=(int)w->x;c.y=(int)w->y;c.cx=(int)w->width;c.cy=(int)w->height;
    c.style=(LONG)w->style;c.dwExStyle=w->exstyle;
    c.lpszName=(const wchar_t *)a->title;c.lpszClass=(const wchar_t *)a->cls;
    memcpy(M(at,sizeof c),&c,sizeof c);
    tell(m,hwnd,WM_NCCREATE,0,at);
    s32 answer=(s32)tell(m,hwnd,WM_CREATE,0,at);
    w_free(m,at);
    return answer!=-1;
}
void w_window_shown(Machine *m,u64 hwnd)
{
    const GuestWindow *w=find(&m->d,hwnd);
    if(!w || !w->proc) return;
    s32 at[2];
    w_client(&m->d,hwnd,at);
    u32 dx=2*(u32)(at[0]-(s32)w->x),dy=(u32)(at[1]-(s32)w->y)+dx/2;
    u32 width=w->width>dx?w->width-dx:0,height=w->height>dy?w->height-dy:0;
    tell(m,hwnd,WM_SHOWWINDOW,1,0);
    tell(m,hwnd,WM_ACTIVATEAPP,1,0);
    tell(m,hwnd,WM_ACTIVATE,WA_ACTIVE,0);
    tell(m,hwnd,WM_SETFOCUS,0,0);
    tell(m,hwnd,WM_SIZE,SIZE_RESTORED,(u16)width|(u64)(u16)height<<16);
    tell(m,hwnd,WM_MOVE,0,(u16)at[0]|(u64)(u16)at[1]<<16);
}
