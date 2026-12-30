#include "w32_history.h"
#include "w32_threads.h"
#include <wchar.h>
#include "w32_windows.h"
typedef struct { u32 hwnd,id,proc,tid,due,period; } UserTimer;
static UserTimer timers[64];
static u32 last_time,last_pos,timer_id;
static struct { u32 hwnd,flags,period,due,x,y; } tracking;

void w_window_gone(u32 hwnd)
{
    if (tracking.hwnd==hwnd) tracking.flags=0;
    for (u32 i=0;i<64;++i) if (timers[i].hwnd==hwnd) timers[i].period=0;
}

static u32 timer(WApi api,const u32 *a)
{
    UserTimer *slot=NULL;
    for (u32 i=0;i<64;++i) {
        UserTimer *t=timers+i;
        if (!t->period) { if (!slot) slot=t; continue; }
        if (t->hwnd==a[0] && t->id==a[1] && t->tid==w_thread->tid) { slot=t; break; }
    }
    if (!slot) return w_error(8);
    if (api==A_KillTimer) {
        if (!slot->period) return 0;
        slot->period=0; return 1;
    }
    if (a[0] && !w_lookup_window(a[0])) return w_error(1400);
    u32 period=a[2]<10 ? 10 : a[2]>INT32_MAX ? INT32_MAX : a[2];
    u32 id=a[0] || slot->period ? a[1] : ++timer_id;
    *slot=(UserTimer){a[0],id,a[3],w_thread->tid,w_ms+period,period};
    return id ? id : 1;
}

static int pending(const u32 *a)
{
    for (u32 i=0;i<64;++i) {
        UserTimer *t=timers+i;
        if (!t->period || t->tid!=w_thread->tid || (s32)(w_ms-t->due)<0) continue;
        if (!a) return 1;
        if (a[1] && (a[1]==UINT32_MAX ? t->hwnd!=0 : a[1]!=t->hwnd)) continue;
        if ((a[2] || a[3]) && (a[2]>0x113 || a[3]<0x113)) continue;
        u32 row[]={t->hwnd,0x113,t->id,t->proc,w_ms,w_x,w_y};
        memcpy(w_ptr(a[0],28,1),row,28);
        if (a[4]&1) t->due=w_ms+t->period;
        last_time=w_ms; last_pos=(w_x&65535)|(w_y<<16); return 1;
    }
    return 0;
}
/* A post past QUOTA fails, as it does at the Windows queue limit. The rest
 * stays free for the player's input while a guest is too busy to read. */
enum { QUEUE=1024, QUOTA=QUEUE-128 };
static u32 registered[128],target[QUEUE],changed[17];

static u32 queue[QUEUE][7],head,count,keyboard;
static u8 keys[256];
static u32 key_info[256];

void w_clear_keys(void)
{
    for (u32 i=0;i<256;++i) if (keys[i]) w_post(0x101,i,key_info[i]|0xc0000000u);
}

static void enqueue(u32 hwnd,u32 msg,u32 wp,u32 lp)
{
    if (msg==0x100 || msg==0x101) {
        keys[wp&255]=msg==0x100;
        key_info[wp&255]=lp;
        if (keyboard) {
            u32 args[]={0,wp,lp};
            if (w_callback(keyboard,args,3,0)) return;
        }
    }
    if (msg==0x200 && count && queue[(head+count-1)%QUEUE][1]==msg) --count;
    if (count==QUEUE) return;
    u32 record[]={hwnd,msg,wp,lp,w_ms,w_x,w_y};
    target[(head+count)%QUEUE]=0;
    changed[0]|=msg>=0x100 && msg<=0x109 ? 1u : msg==0x200 ? 2u : msg==15 ? 32u : 8u;
    memcpy(queue[(head+count++)%QUEUE],record,sizeof record);
}

void w_post(u32 msg,u32 wp,u32 lp) { enqueue(w_window,msg,wp,lp); }

static u32 track_mouse(u32 p)
{
    if (!p || rd32(p)!=16) return w_error(87);
    u32 flags=rd32(p+4),hwnd=rd32(p+8),period=rd32(p+12);
    if (flags&0x40000000) {
        wr32(p+4,tracking.flags); wr32(p+8,tracking.flags ? tracking.hwnd : 0);
        wr32(p+12,tracking.flags ? tracking.period : 0); return 1;
    }
    if (!hwnd || !w_lookup_window(hwnd)) return w_error(1400);
    if (flags&~0x80000003u) return w_error(120);
    if (flags&0x80000000u) {
        if (tracking.hwnd==hwnd) tracking.flags&=~flags;
        return 1;
    }
    if (hwnd!=w_window) return w_error(120);
    tracking.hwnd=hwnd; tracking.flags|=flags;
    tracking.period=period==UINT32_MAX || !period ? 400 : period;
    tracking.due=w_ms+tracking.period; tracking.x=w_x; tracking.y=w_y;
    return 1;
}

static void check_mouse(void)
{
    if (!tracking.flags || count==QUEUE) return;
    Window *w=w_lookup_window(tracking.hwnd);
    if (!w) { tracking.flags=0; return; }
    if (!w_focused || w_x-w->rect[0]>=w->rect[2]-w->rect[0] || w_y-w->rect[1]>=w->rect[3]-w->rect[1]) {
        if (tracking.flags&2) enqueue(w->hwnd,0x2a3,0,0);
        tracking.flags=0;
    } else if (tracking.x!=w_x || tracking.y!=w_y) {
        tracking.due=w_ms+tracking.period; tracking.x=w_x; tracking.y=w_y;
    } else if ((tracking.flags&1) && (s32)(w_ms-tracking.due)>=0) {
        enqueue(w->hwnd,0x2a1,0,w_client_point()); tracking.flags&=~1u;
    }
}

u32 w_message(WApi api,const u32 *a)
{
    switch (api) {
    case A__TrackMouseEvent: return track_mouse(a[0]);
    case A_GetMessageTime: return last_time;
    case A_GetMessagePos: return last_pos;
    case A_SetTimer: case A_KillTimer: return timer(api,a);
    case A_wvsprintfA: return w_format_ansi(a[0],w_str(a[1]),a[2]);
    case A_RegisterWindowMessageA: {
        u32 p=w_thread->cpu.esp-528;
        const char *name=w_str(a[0]);
        if (strlen(name)>255) return w_error(87);
        for (u32 i=0;i<=strlen(name);++i) wr16(p+2*i,(u8)name[i]);
        return w_message(A_RegisterWindowMessageW,&p);
    }
    case A_RegisterWindowMessageW: {
        const wchar_t *name=w_utf16(a[0]);
        if (!*name || wcslen(name)>255) return w_error(87);
        for (u32 i=0;i<128;++i) {
            if (!registered[i]) {
                u32 n=2+2*(u32)wcslen(name);
                registered[i]=w_alloc(n); memcpy(w_ptr(registered[i],n,1),name,n);
            }
            if (!_wcsicmp(w_utf16(registered[i]),name)) return 0xc000+i;
        }
        return w_error(8);
    }
    case A_PostThreadMessageA: case A_PostThreadMessageW: {
        if (!a[0] || a[0]>17 || threads[a[0]-1].tid!=a[0] || threads[a[0]-1].done) return w_error(1444);
        if (count>=QUOTA) return w_error(1816);
        u32 i=(head+count++)%QUEUE,record[]={0,a[1],a[2],a[3],w_ms,w_x,w_y};
        memcpy(queue[i],record,28); target[i]=a[0]; changed[a[0]-1]|=8; return 1;
    }
    case A_WaitMessage: case A_GetQueueStatus:
        for (;;) {
            check_mouse();
            u32 flags=pending(NULL) ? 16 : 0,tid=w_thread->tid;
            for (u32 i=0;i<count;++i) {
                u32 j=(head+i)%QUEUE,msg=queue[j][1];
                if (target[j] && target[j]!=tid) continue;
                flags|=target[j] ? 8u : msg>=0x100 && msg<=0x109 ? 1u : msg==0x200 ? 2u : msg==15 ? 32u : 8u;
            }
            if (api==A_GetQueueStatus) {
                u32 old=changed[tid-1]&a[0]; changed[tid-1]&=~a[0];
                return ((flags&a[0])<<16)|old;
            }
            if (flags) return 1;
            w_wait();
        }
    case A_PostQuitMessage: w_post(0x12,a[0],0); return 0;
    case A_PostMessageA:
        if (a[0] && !w_lookup_window(a[0])) return w_error(1400);
        if (count>=QUOTA) return w_error(1816);
        enqueue(a[0],a[1],a[2],a[3]);
        return 1;
    case A_GetMessageA: {
        u32 filter[]={a[0],a[1],a[2],a[3],1};
        while (!w_message(A_PeekMessageA,filter)) w_wait();
        return rd32(a[0]+4)!=0x12;
    }
    case A_PeekMessageW: case A_PeekMessageA:
        check_mouse();
        for (u32 i=0;i<count;++i) {
            u32 *row=queue[(head+i)%QUEUE];
            u32 tid=target[(head+i)%QUEUE];
            if (tid && tid!=w_thread->tid) continue;
            if (a[1]==UINT32_MAX ? row[0]!=0 : a[1] && a[1]!=row[0]) continue;
            if (row[1]!=0x12 && (a[2] || a[3]) && (row[1]<a[2] || row[1]>a[3])) continue;
            last_time=row[4]; last_pos=(row[5]&65535)|(row[6]<<16);
            memcpy(w_ptr(a[0],28,1),row,28);
            if (a[4]&1) {
                for (;i>0;--i) {
                    target[(head+i)%QUEUE]=target[(head+i-1)%QUEUE];
                    memcpy(queue[(head+i)%QUEUE],queue[(head+i-1)%QUEUE],28);
                }
                head=(head+1)%QUEUE; --count;
            }
            return 1;
        }
        return (u32)pending(a);
    case A_DispatchMessageW: case A_DispatchMessageA:
        if (rd32(a[0]+4)==0x113 && rd32(a[0]+12)) {
            u32 args[]={rd32(a[0]),0x113,rd32(a[0]+8),w_ms};
            return w_callback(rd32(a[0]+12),args,4,0);
        }
        return w_send_to(rd32(a[0]),rd32(a[0]+4),rd32(a[0]+8),rd32(a[0]+12));
    case A_TranslateMessage: {
        u32 msg=rd32(a[0]+4),key=w_character(rd32(a[0]+8),keys[16],keys[17]);
        if (msg==0x100 && key) w_post(0x102,key,rd32(a[0]+12));
        return msg==0x100 || msg==0x101 || msg==0x104 || msg==0x105;
    }
    case A_SetWindowsHookExA:
        if (a[0]!=2 || !a[1] || keyboard || (a[3] && a[3]!=w_thread->tid)) return w_error(87);
        keyboard=a[1]; return 1;
    case A_UnhookWindowsHookEx:
        if (a[0]!=1 || !keyboard) return w_error(1404);
        keyboard=0; return 1;
    case A_CallNextHookEx: return 0;
    case A_GetKeyboardState:
        if (!a[0]) return w_error(87);
        for (u32 i=0;i<256;++i) wr8(a[0]+i,keys[i] ? 128 : 0);
        return 1;
    case A_GetAsyncKeyState: case A_GetKeyState: return keys[a[0]&255] ? 0xffff8000u : 0;
    default: w_fail("message API",api);
    }
}

void w_state_messages(Snapshot *s)
{
    SAVE(tracking); SAVE(timers); SAVE(last_time); SAVE(last_pos); SAVE(timer_id);
    SAVE(queue); SAVE(registered); SAVE(target); SAVE(changed);
    SAVE(head);
    SAVE(count);
    SAVE(keyboard);
    SAVE(keys); SAVE(key_info);
}

u32 w_try_format(u32 dest,const char *fmt,u32 arg)
{
    char out[1024];
    u32 n=0;
    while (*fmt && n<1023) {
        if (*fmt!='%') { out[n++]=*fmt++; continue; }
        ++fmt;
        if (*fmt=='%') { out[n++]='%'; ++fmt; continue; }
        int zero=(*fmt=='0'),width=0;
        while (*fmt>='0' && *fmt<='9') {
            width=width*10+*fmt++-'0';
            if (width>1023) return UINT32_MAX;
        }
        if (*fmt=='l' || *fmt=='h') ++fmt;
        u32 v=rd32(arg); arg+=4;
        int len;
        switch (*fmt++) {
        case 's': len=snprintf(out+n,sizeof out-n,"%*s",width,w_str(v)); break;
        case 'c': len=snprintf(out+n,sizeof out-n,"%*c",width,(int)v); break;
        case 'i': case 'd': len=snprintf(out+n,sizeof out-n,zero ? "%0*d" : "%*d",width,(s32)v); break;
        case 'u': len=snprintf(out+n,sizeof out-n,zero ? "%0*u" : "%*u",width,v); break;
        case 'x': len=snprintf(out+n,sizeof out-n,zero ? "%0*x" : "%*x",width,v); break;
        case 'X': len=snprintf(out+n,sizeof out-n,zero ? "%0*X" : "%*X",width,v); break;
        default: return UINT32_MAX;
        }
        if (len<0 || (u32)len>=sizeof out-n) return UINT32_MAX;
        n+=(u32)len;
    }
    out[n]=0;
    memcpy(w_ptr(dest,n+1,1),out,n+1);
    return n;
}

u32 w_format_ansi(u32 dest,const char *fmt,u32 arg)
{
    u32 n=w_try_format(dest,fmt,arg);
    if (n==UINT32_MAX) w_fail("wsprintf format",dest);
    return n;
}

u32 w_format_wide(u32 out,u32 fmt,u32 arg)
{
    u32 n=0;
    while (rd16(fmt) && n<1023) {
        u32 ch=rd16(fmt); fmt+=2;
        if (ch!='%') { wr16(out+2*n++,ch); continue; }
        if (rd16(fmt)=='%') { wr16(out+2*n++,'%'); fmt+=2; continue; }
        int zero=rd16(fmt)=='0',width=0;
        while (rd16(fmt)>='0' && rd16(fmt)<='9') {
            width=width*10+(int)rd16(fmt)-'0'; fmt+=2;
            if (width>1023) return 0;
        }
        int narrow=rd16(fmt)=='h';
        if (narrow || rd16(fmt)=='l') fmt+=2;
        ch=rd16(fmt); fmt+=2;
        u32 v=rd32(arg); arg+=4;
        if (ch=='s' || ch=='S') {
            for (u32 i=0;n<1023;++i) {
                u32 c=narrow || ch=='S' ? rd8(v+i) : rd16(v+2*i);
                if (!c) break;
                wr16(out+2*n++,c);
            }
        } else if (ch=='c') wr16(out+2*n++,v);
        else {
            char buf[1024];
            int len;
            if (ch=='d' || ch=='i') len=snprintf(buf,sizeof buf,zero ? "%0*d" : "%*d",width,(s32)v);
            else if (ch=='u') len=snprintf(buf,sizeof buf,zero ? "%0*u" : "%*u",width,v);
            else if (ch=='x') len=snprintf(buf,sizeof buf,zero ? "%0*x" : "%*x",width,v);
            else if (ch=='X') len=snprintf(buf,sizeof buf,zero ? "%0*X" : "%*X",width,v);
            else return 0;
            for (int i=0;i<len && n<1023;++i) wr16(out+2*n++,(u8)buf[i]);
        }
    }
    wr16(out+2*n,0); return n;
}

u32 w_dialog(WApi api,const u32 *a)
{
    switch (api) {
    case A_EndDialog: return w_user(A_DestroyWindow,a);
    case A_SetDlgItemTextA: {
        u32 args[]={w_user(A_GetDlgItem,a),a[2]};
        return args[0] ? w_user(A_SetWindowTextA,args) : 0;
    }
    case A_IsDlgButtonChecked: return w_send_to(w_user(A_GetDlgItem,a),0xf0,0,0);
    case A_TranslateAcceleratorA: return w_menu(api,a);
    case A_wvsprintfW: return w_format_wide(a[0],a[1],a[2]);
    case A_wsprintfW: return w_format_wide(a[0],a[1],w_thread->cpu.esp+12);
    default: return 0;
    }
}
