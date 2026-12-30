/* Virtual desktop. Persist guest addresses and values only, with no host
   handles, input sampling or messages sent to a native window. */
#include "window_events.h"
#include <windows.h>

static GuestWindow *lookup(Device *d,u64 hwnd)
{
    if(hwnd) for(u32 j=0;j<16;j++) if(d->windows[j].hwnd==hwnd) return d->windows+j;
    return NULL;
}
u64 w_proc(Device *d,u64 hwnd)
{
    GuestWindow *w=lookup(d,hwnd);
    return w?w->proc:0;
}

static u64 duplicate(Machine *m,u64 text)
{
    return text?w_copy(m,w_wide(m,text),2*(wcslen(w_wide(m,text))+1)):0;
}
static int same_key(Machine *m,u64 left,u64 right)
{
    if(left<=65535 || right<=65535) return left==right;
    return !_wcsicmp(w_wide(m,left),w_wide(m,right));
}
static void clear_property(Machine *m,Property *p)
{
    if(p->key>65535) w_free(m,p->key);
    memset(p,0,sizeof *p);
}
static u64 property(Machine *m,const char *name,u64 hwnd,u64 key)
{
    Property *slot=NULL;
    if(!key) return 0;
    for(u32 j=0;j<128;j++){
        Property *p=m->d.props+j;
        if(!p->hwnd) slot=p;
        if(p->hwnd!=hwnd || !same_key(m,key,p->key)) continue;
        if(IS("SetPropW")){p->value=A(2);return 1;}
        u64 result=p->value;
        if(IS("RemovePropW")) clear_property(m,p);
        return result;
    }
    if(!slot || !IS("SetPropW")) return 0;
    slot->key=key<=65535?key:duplicate(m,key);
    if(!slot->key) return 0;
    slot->value=A(2);slot->hwnd=hwnd;return 1;
}

/* A US keyboard's text for one key, for messages and ToUnicode. */
u32 w_character(const u8 *keys,u32 vk)
{
    int shift=!!(keys[VK_SHIFT]&128);
    u32 ch=0;
    if(vk>='A' && vk<='Z'){
        ch=vk+((shift^(keys[VK_CAPITAL]&1))?0:32);
        if(keys[VK_CONTROL]&128) ch=vk-'A'+1;
    }else if(vk>='0' && vk<='9') ch=shift?(u8)")!@#$%^&*("[vk-'0']:vk;
    else if(vk>=VK_NUMPAD0 && vk<=VK_NUMPAD9) ch=vk-VK_NUMPAD0+'0';
    else if(vk==VK_SPACE || vk==VK_TAB || vk==VK_BACK || vk==VK_RETURN || vk==VK_ESCAPE) ch=vk;
    else if(vk>=0xba && vk<=0xc0) ch=(u8)(shift?":+<_>?~":";=,-./" "\x60")[vk-0xba];
    else if(vk>=0xdb && vk<=0xde) ch=(u8)(shift?"{|}\"":"[\\]'")[vk-0xdb];
    else if(vk==VK_DECIMAL) ch='.';
    else if(vk>=VK_MULTIPLY && vk<=VK_DIVIDE) ch=(u8)"*+ -./"[vk-VK_MULTIPLY];
    return ch;
}
static u64 key_text(Machine *m)
{
    if(!A(2) || !A(3) || (s32)U(4)<=0 || (U(1)&0x8000)) return 0;
    u32 ch=w_character(R(A(2),256),U(0));
    if(!ch) return 0;
    PUT(A(3),2,ch);return 1;
}

static u64 ansi_title(Machine *m,u64 a)
{
    if(!a) return 0;
    int n=MultiByteToWideChar(1252,0,STR(a),-1,NULL,0);
    if(n<=0) return 0;
    u64 copy=w_alloc(m,2ull*n);
    if(copy) MultiByteToWideChar(1252,0,STR(a),-1,(wchar_t *)M(copy,2ull*n),n);
    return copy;
}
static u32 find_class(Machine *m,u64 key,int wide)
{
    if(!key) return 0;
    wchar_t converted[256];
    if(!wide && key>65535 && !MultiByteToWideChar(1252,0,STR(key),-1,converted,256)) return 0;
    for(u32 j=0;j<16;j++){
        u64 text=GET(W_CLASS(j)+64,8);
        if(!text) continue;
        if(key<=65535 ? key==j+1 :
           !_wcsicmp(w_wide(m,text),wide?w_wide(m,key):converted)) return j+1;
    }
    return 0;
}
static u64 classes(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),err=m->d.scratch+48;
    int wide=name[strlen(name)-1]=='W';
    if(!strncmp(name,"RegisterClass",13)){
        int ex=strstr(name,"Ex")!=NULL;
        if(!a || (ex && GET(a,4)!=80) || GET(a+64,8)<=65535){PUT(err,4,87);return 0;}
        u64 key=GET(a+64,8);
        if(find_class(m,key,wide)){PUT(err,4,1410);return 0;}
        for(u32 j=0;j<16;j++){
            u64 slot=W_CLASS(j);
            if(GET(slot+64,8)) continue;
            u64 text=wide?duplicate(m,key):ansi_title(m,key);
            if(!text) break;
            memset(M(slot,80),0,80);
            if(ex) memcpy(M(slot,80),R(a,80),80);
            else{
                PUT(slot,4,80);PUT(slot+4,4,GET(a,4));
                memcpy(M(slot+8,64),R(a+8,64),64);
            }
            PUT(slot+64,8,text);
            m->d.wndproc=GET(slot+8,8);
            return j+1;
        }
        PUT(err,4,8);return 0;
    }
    int query=IS("GetClassInfoExW");
    u32 atom=find_class(m,query?b:a,wide);
    if(!atom){PUT(err,4,1411);return 0;}
    u64 slot=W_CLASS(atom-1);
    if(query){
        if(!c) return 0;
        memcpy(M(c,80),R(slot,80),80);return atom;
    }
    for(u32 j=0;j<16;j++) if(GET(W_ATOM(j),4)==atom){PUT(err,4,1412);return 0;}
    w_free(m,GET(slot+64,8));memset(M(slot,80),0,80);return 1;
}
static u64 create(Machine *m,int wide)
{
    Device *v=&m->d;
    for(u32 i=0;i<16;i++){
        GuestWindow *w=v->windows+i;
        if(w->hwnd) continue;
        u32 atom=find_class(m,A(1),wide);
        PUT(W_ATOM(i),4,atom);
        w->hwnd=0x57000001+i;w->proc=atom?GET(W_CLASS(atom-1)+8,8):0;
        w->exstyle=U(0);w->style=U(3);
        w->x=U(4)==0x80000000?0:U(4);w->y=U(5)==0x80000000?0:U(5);
        w->width=U(6)==0x80000000?1280:U(6);w->height=U(7)==0x80000000?720:U(7);
        w->invalid=1;
        if(A(8) || GET(v->scratch+W_DPI,8)){
            u64 p=GET(v->scratch+W_DPI,8);
            if(!p){p=w_alloc(m,272);PUT(v->scratch+W_DPI,8,p);}
            if(p){PUT(p+16+16*i,8,A(8));PUT(p+24+16*i,8,0);}
        }
        WindowArgs args={A(1),A(2),A(8),A(9),A(10),A(11)};
        w->title=wide?duplicate(m,A(2)):ansi_title(m,A(2));
        u64 hwnd=v->window=w->hwnd;
        /* An object passed here is only ever delivered by the creation messages. */
        if(!args.param || w_window_made(m,hwnd,&args)) return hwnd;
        w_free(m,w->title);memset(w,0,sizeof *w);
        if(v->window==hwnd) v->window=0;
        return 0;
    }
    return 0;
}
static u64 window_long(GuestWindow *w,const char *name,s32 index,u64 value)
{
    int set=name[0]=='S',ptr=strstr(name,"Ptr")!=NULL;
    if(index==GWL_STYLE || index==GWL_EXSTYLE){
        u32 *field=index==GWL_STYLE?&w->style:&w->exstyle;
        u32 old=*field;
        if(set) *field=(u32)value;
        return old;
    }
    if(index!=GWLP_WNDPROC && index!=GWLP_USERDATA) return 0;
    u64 *field=index==GWLP_WNDPROC?&w->proc:&w->user,old=*field;
    if(set) *field=ptr?value:(u32)value;
    return ptr?old:(u32)old;
}

static void bounds(GuestWindow *w,RECT *r,int client)
{
    u32 edge=w->style&WS_THICKFRAME?8:w->style&WS_BORDER?1:0;
    u32 caption=(w->style&WS_CAPTION)==WS_CAPTION?23:0;
    r->left=client?0:(LONG)w->x;r->top=client?0:(LONG)w->y;
    u32 dx=client?2*edge:0,dy=client?2*edge+caption:0;
    r->right=(LONG)((u32)r->left+(w->width>dx?w->width-dx:0));
    r->bottom=(LONG)((u32)r->top+(w->height>dy?w->height-dy:0));
}
/* The client area's place on the virtual screen. */
void w_client(Device *d,u64 hwnd,s32 at[2])
{
    GuestWindow *w=lookup(d,hwnd);
    at[0]=at[1]=0;
    if(!w) return;
    u32 edge=w->style&WS_THICKFRAME?8:w->style&WS_BORDER?1:0;
    u32 caption=(w->style&WS_CAPTION)==WS_CAPTION?23:0;
    at[0]=(s32)(w->x+edge);at[1]=(s32)(w->y+edge+caption);
}
static u64 show(GuestWindow *w,u32 cmd)
{
    u32 old=w->style;
    if(cmd==SW_HIDE) w->style&=~WS_VISIBLE;
    else{
        w->style|=WS_VISIBLE;
        if(cmd!=SW_SHOW && cmd!=SW_SHOWNA){
            w->style&=~(WS_MINIMIZE|WS_MAXIMIZE);
            if(cmd==SW_MINIMIZE || cmd==SW_SHOWMINIMIZED || cmd==SW_SHOWMINNOACTIVE ||
               cmd==SW_FORCEMINIMIZE) w->style|=WS_MINIMIZE;
            if(cmd==SW_MAXIMIZE) w->style|=WS_MAXIMIZE;
        }
        w->invalid=1;
    }
    return !!(old&WS_VISIBLE);
}
/* Preserve the save format by using the reserved tail of guest scratch. */
typedef struct CursorState {RECT clip;u32 active,count;u64 cursor;} CursorState;
static LONG clamp_pos(LONG x,LONG low,LONG end)
{
    return x<low?low:x>=end?end-1:x;
}
static u64 desktop(Machine *m,const char *name)
{
    Device *v=&m->d;
    u64 a=A(0),b=A(1);
    RECT screen={0,0,v->width?(LONG)v->width:1280,v->height?(LONG)v->height:720};
    if(IS("EnumDisplayMonitors")){
        if(!A(2)) return 0;
        if(b){
            const RECT *clip=(const RECT *)R(b,sizeof screen);
            screen.left=max(screen.left,clip->left);screen.top=max(screen.top,clip->top);
            screen.right=min(screen.right,clip->right);screen.bottom=min(screen.bottom,clip->bottom);
            if(screen.left>=screen.right || screen.top>=screen.bottom) return 1;
        }
        u64 copy=w_copy(m,&screen,sizeof screen);
        if(!copy) return 0;
        u64 result=w_call(m,A(2),1,a,copy,A(3));
        w_free(m,copy);return (u32)result!=0;
    }
    CursorState *s=(CursorState *)M(v->scratch+416,sizeof(CursorState));
    if(IS("ShowCursor")) return s->count+=U(0)?1u:UINT32_MAX;
    if(IS("SetCursor")){u64 old=s->cursor;s->cursor=a;return old;}
    if(IS("GetCursor")) return s->cursor;
    if(IS("ClipCursor")){
        if(a){
            RECT clip;
            memcpy(&clip,R(a,sizeof clip),sizeof clip);
            if(clip.left>=clip.right || clip.top>=clip.bottom) return 0;
            s->clip=clip;
        }
        s->active=a!=0;
    }
    RECT r=s->active?s->clip:screen;
    if(IS("GetClipCursor")){
        if(!a) return 0;
        memcpy(M(a,sizeof r),&r,sizeof r);return 1;
    }
    if(IS("SetCursorPos")){v->mouse_x=(s32)a;v->mouse_y=(s32)b;}
    v->mouse_x=clamp_pos(v->mouse_x,r.left,r.right);
    v->mouse_y=clamp_pos(v->mouse_y,r.top,r.bottom);
    if(IS("GetCursorPos")){
        if(!a) return 0;
        PUT(a,4,v->mouse_x);PUT(a+4,4,v->mouse_y);
    }
    return 1;
}

u64 w_windows(Machine *m,const char *name)
{
    Device *v=&m->d;
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("EnumDisplayMonitors") || strstr(name,"Cursor")) return desktop(m,name);
    if(IS("ToUnicode")) return key_text(m);
    if(!strncmp(name,"RegisterClass",13) || !strncmp(name,"UnregisterClass",15) ||
       IS("GetClassInfoExW")) return classes(m,name);
    if(IS("CreateWindowExW") || IS("CreateWindowExA")) return create(m,IS("CreateWindowExW"));
    GuestWindow *w=lookup(v,a);
    if(IS("GetDpiForWindow")) return w || a==0x57000000?96:0;
    if(IS("MonitorFromWindow")){
        if(a==0x57000000 || (b&3)) return 1;
        if(!w) return 0;
        return (s32)w->x<(s32)(v->width?v->width:1280) && (s32)w->y<(s32)(v->height?v->height:720) &&
               (s32)(w->x+w->width)>0 && (s32)(w->y+w->height)>0;
    }
    if(IS("IsWindow")) return w!=NULL || a==0x57000000;
    if(!w) return 0;
    if(IS("GetClassNameW")){
        u32 atom=(u32)GET(W_ATOM(w-v->windows),4);
        if(!atom || !b || (s32)c<=0) return 0;
        const wchar_t *text=w_wide(m,GET(W_CLASS(atom-1)+64,8));
        size_t n=wcslen(text);
        if(n>=U(2)) n=U(2)-1;
        memmove(M(b,2*n+2),text,2*n);PUT(b+2*n,2,0);return n;
    }
    if(IS("DestroyWindow")){
        for(u32 i=0;i<128;i++) if(v->props[i].hwnd==a) clear_property(m,v->props+i);
        if(GET(v->scratch+W_CAPTURE,8)==a) PUT(v->scratch+W_CAPTURE,8,0);
        for(u32 i=0;i<2;i++) if(GET(W_RAW_TARGET(i),8)==a){
            PUT(W_RAW_TARGET(i),8,0);
            v->raw_mask&=~(1u<<i);v->no_legacy&=~(1u<<i);
        }
        PUT(W_ATOM(w-v->windows),4,0);PUT(W_PIXEL(w-v->windows),4,0);
        w_free(m,w->title);memset(w,0,sizeof *w);
        if(v->window==a){
            v->window=0;
            for(u32 j=0;j<16;j++) if(v->windows[j].hwnd) v->window=v->windows[j].hwnd;
        }
        return 1;
    }
    if(strstr(name,"PropW")) return property(m,name,a,b);
    if(strstr(name,"WindowLong")) return window_long(w,name,(s32)b,c);
    if(IS("SetWindowTextA")){
        u64 copy=ansi_title(m,b);
        if(b && !copy) return 0;
        w_free(m,w->title);w->title=copy;return 1;
    }
    if(IS("GetWindowTextA") || IS("GetWindowTextLengthA")){
        const wchar_t *title=w->title?w_wide(m,w->title):L"";
        int len=WideCharToMultiByte(1252,0,title,-1,NULL,0,NULL,NULL);
        if(len<=0) return 0;
        if(IS("GetWindowTextLengthA")) return (u32)len-1;
        if(!b || (s32)c<=0) return 0;
        char *tmp=malloc((size_t)len);
        if(!tmp) return 0;
        WideCharToMultiByte(1252,0,title,-1,tmp,len,NULL,NULL);
        u32 n=min(U(2),(u32)len)-1;
        memcpy(M(b,n+1),tmp,n);PUT(b+n,1,0);free(tmp);return n;
    }
    if(IS("SetWindowTextW")){
        u64 title=duplicate(m,b);
        if(b && !title) return 0;
        w_free(m,w->title);w->title=title;return 1;
    }
    if(IS("GetWindowTextW") || IS("GetWindowTextLengthW")){
        const wchar_t *s=w->title?w_wide(m,w->title):L"";
        size_t n=wcslen(s);
        if(IS("GetWindowTextLengthW")) return n;
        if(!b || (s32)c<=0) return 0;
        if(n>=U(2)) n=U(2)-1;
        memcpy(M(b,2*n+2),s,2*n);PUT(b+2*n,2,0);return n;
    }
    if(IS("ShowWindow")){
        u64 was=show(w,U(1));
        if(!was && w->style&WS_VISIBLE && w->user) w_window_shown(m,a);
        return was;
    }
    if(IS("IsZoomed")) return !!(w->style&WS_MAXIMIZE);
    if(IS("IsIconic")) return !!(w->style&WS_MINIMIZE);
    if(IS("SetWindowPos")){
        u32 flags=U(6);
        if(!(flags&SWP_NOMOVE)){w->x=U(2);w->y=U(3);}
        if(!(flags&SWP_NOSIZE)){w->width=U(4);w->height=U(5);w->invalid=1;}
        if(flags&SWP_SHOWWINDOW) show(w,SW_SHOW);
        if(flags&SWP_HIDEWINDOW) show(w,SW_HIDE);
        return 1;
    }
    if(IS("ScreenToClient") || IS("ClientToScreen")){
        u32 sign=IS("ClientToScreen")?1:UINT32_MAX;
        s32 at[2];
        w_client(v,a,at);
        PUT(b,4,GET(b,4)+sign*(u32)at[0]);PUT(b+4,4,GET(b+4,4)+sign*(u32)at[1]);return 1;
    }
    if(IS("GetWindowPlacement")){
        if(!b || GET(b,4)!=sizeof(WINDOWPLACEMENT)) return 0;
        WINDOWPLACEMENT p={0};p.length=sizeof p;
        p.showCmd=w->style&WS_MINIMIZE?SW_SHOWMINIMIZED:w->style&WS_MAXIMIZE?SW_MAXIMIZE:SW_SHOWNORMAL;
        bounds(w,&p.rcNormalPosition,0);memcpy(M(b,sizeof p),&p,sizeof p);return 1;
    }
    if(IS("GetWindowRect") || IS("GetClientRect")){
        if(!b) return 0;
        bounds(w,(RECT *)M(b,16),IS("GetClientRect"));return 1;
    }
    if(IS("InvalidateRect")){w->invalid=1;return 1;}
    if(IS("ValidateRect") || IS("UpdateWindow")){w->invalid=0;return 1;}
    if(IS("GetUpdateRect")){
        if(b){
            if(w->invalid) bounds(w,(RECT *)M(b,16),1);
            else memset(M(b,16),0,16);
        }
        return w->invalid;
    }
    if(IS("BeginPaint") && b && !w->painting){
        PAINTSTRUCT ps={0};ps.hdc=(HDC)(uintptr_t)1;
        if(w->invalid) bounds(w,&ps.rcPaint,1);
        memcpy(M(b,sizeof ps),&ps,sizeof ps);w->invalid=0;w->painting=1;return 1;
    }
    if(IS("EndPaint") && b && w->painting){w->painting=0;return 1;}
    return 0;
}
