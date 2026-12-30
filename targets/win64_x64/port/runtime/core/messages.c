/* Headless USER32 queue. Only the base's recorded scan codes and relative
   mouse deltas enter it. Tokens, messages and key state all rewind together. */
#include "w64.h"
#include <windows.h>

typedef struct Key { u8 vk,scan,extended; } Key;
/* USB usage to virtual key and set 1 scan code. */
static Key key(u32 sc)
{
    static const u8 letters[]={30,48,46,32,18,33,34,35,23,36,37,38,50,49,24,25,16,19,31,20,22,47,17,45,21,44};
    static const Key middle[]={
        {13,28,0},{27,1,0},{8,14,0},{9,15,0},{32,57,0},{VK_OEM_MINUS,12,0},{VK_OEM_PLUS,13,0},
        {VK_OEM_4,26,0},{VK_OEM_6,27,0},{VK_OEM_5,43,0},{VK_OEM_5,43,0},{VK_OEM_1,39,0},
        {VK_OEM_7,40,0},{VK_OEM_3,41,0},{VK_OEM_COMMA,51,0},{VK_OEM_PERIOD,52,0},{VK_OEM_2,53,0},
        {VK_CAPITAL,58,0}
    };
    static const Key right[]={
        {VK_SNAPSHOT,55,1},{VK_SCROLL,70,0},{VK_PAUSE,69,0},{VK_INSERT,82,1},{VK_HOME,71,1},
        {VK_PRIOR,73,1},{VK_DELETE,83,1},{VK_END,79,1},{VK_NEXT,81,1},{VK_RIGHT,77,1},
        {VK_LEFT,75,1},{VK_DOWN,80,1},{VK_UP,72,1},{VK_NUMLOCK,69,1},{VK_DIVIDE,53,1},
        {VK_MULTIPLY,55,0},{VK_SUBTRACT,74,0},{VK_ADD,78,0},{VK_RETURN,28,1},{VK_NUMPAD1,79,0},
        {VK_NUMPAD2,80,0},{VK_NUMPAD3,81,0},{VK_NUMPAD4,75,0},{VK_NUMPAD5,76,0},{VK_NUMPAD6,77,0},
        {VK_NUMPAD7,71,0},{VK_NUMPAD8,72,0},{VK_NUMPAD9,73,0},{VK_NUMPAD0,82,0},{VK_DECIMAL,83,0}
    };
    static const Key held[]={
        {VK_CONTROL,29,0},{VK_SHIFT,42,0},{VK_MENU,56,0},{VK_LWIN,91,1},
        {VK_CONTROL,29,1},{VK_SHIFT,54,0},{VK_MENU,56,1},{VK_RWIN,92,1}
    };
    Key none={0};
    if(sc>=4 && sc<=29){none.vk=(u8)(sc-4+'A');none.scan=letters[sc-4];}
    else if(sc>=30 && sc<=39){none.vk=(u8)((sc-29)%10+'0');none.scan=(u8)(sc-28);}
    else if(sc>=58 && sc<=69){none.vk=(u8)(VK_F1+sc-58);none.scan=(u8)(sc<68?sc+1:sc+19);}
    else if(sc>=40 && sc<=57) return middle[sc-40];
    else if(sc>=70 && sc<=99) return right[sc-70];
    else if(sc>=224 && sc<=231) return held[sc-224];
    return none;
}
/* The left and right modifiers keep their own state beside the common one. */
static const u8 sided[]={VK_LCONTROL,VK_LSHIFT,VK_LMENU,0,VK_RCONTROL,VK_RSHIFT,VK_RMENU,0};
static u32 make_code(u32 vk)
{
    for(u32 i=0;i<8;i++) if(sided[i] && sided[i]==vk){
        Key k=key(224+i);
        return k.scan|(k.extended?0xe000u:0);
    }
    for(u32 i=4;i<232 && vk;i++){
        Key k=key(i);
        if(k.vk==vk) return k.scan|(k.extended?0xe000u:0);
    }
    return 0;
}
static u32 from_code(u32 code,int side)
{
    if((code&255)==55 && !(code>>8)) return VK_MULTIPLY; /* Print Screen shares it. */
    for(u32 i=4;i<232 && (code&255);i++){
        Key k=key(i);
        if(k.scan!=(code&255) || ((code>>8) && !k.extended)) continue;
        return side && i>=224 && sided[i-224]?sided[i-224]:k.vk;
    }
    return 0;
}
static void set_key(Device *d,u32 usage,u32 vk,int down)
{
    if(vk==VK_CAPITAL || vk==VK_NUMLOCK || vk==VK_SCROLL){
        u8 was=d->keys[vk],toggle=(u8)((was&1)^(down && !(was&128)));
        d->keys[vk]=(u8)((down?128:0)|toggle);
        return;
    }
    if(usage>=224 && sided[usage-224]){
        d->keys[sided[usage-224]]=down?128:0;
        down=(d->keys[sided[(usage-224)&3]]|d->keys[sided[((usage-224)&3)+4]])&128;
    }
    d->keys[vk]=down?128:0;
}
static int post(Device *d,u32 msg,u64 w,u64 l)
{
    if(d->pending>=128) return 0;
    Message *p=d->messages+d->pending++;
    p->msg=msg;p->w=w;p->l=l;p->ms=d->ms;return 1;
}
static void raw(Machine *m,RAWINPUT *r,u32 kind)
{
    Device *d=&m->d;
    u32 i=d->serial++%256;
    r->header.dwType=kind;r->header.hDevice=(HANDLE)(u64)(kind+1);
    r->header.dwSize=kind?40:48;
    memcpy(d->packets[i],r,48);
    if(post(d,WM_INPUT,0,0x57400000ull+i))
        PUT(W_RECIPIENT(d->pending-1),8,GET(W_RAW_TARGET(kind),8));
}
void w_pump_input(Machine *m)
{
    if(m->pump) m->pump(m);
    w_drain_input(m);
}
void w_drain_input(Machine *m)
{
    Device *d=&m->d;
    while(d->first!=d->last && d->pending<=126){
        u32 e=d->queue[d->first++%64];
        Key k=key(e&65535);
        u32 vk=k.vk;
        if(!vk) continue;
        int down=!!(e&65536);
        u32 msg=down?WM_KEYDOWN:WM_KEYUP;
        u32 flags=1|((u32)k.scan<<16)|((u32)k.extended<<24)|((d->keys[vk]&128)?1u<<30:0)|(down?0:1u<<31);
        set_key(d,e&65535,vk,down);
        u32 offset=k.scan+(k.extended?128u:0u);
        u8 value=down?128:0;
        if(m->input_change && d->scans[offset]!=value)
            m->input_change(m,1,offset,value);
        d->scans[offset]=value;
        if(d->raw_mask&2){
            RAWINPUT r={0};
            r.data.keyboard.VKey=(USHORT)vk;r.data.keyboard.MakeCode=(USHORT)k.scan;
            r.data.keyboard.Message=msg;r.data.keyboard.Flags=(USHORT)((down?RI_KEY_MAKE:RI_KEY_BREAK)|(k.extended?RI_KEY_E0:0));
            raw(m,&r,1);
        }
        if(!(d->no_legacy&2)) post(d,msg,vk,flags);
#ifdef W64_PERIPHERALS
        if(down) w_hotkey(m,vk,flags>>30);
#endif
    }
    if(m->input_change) m->input_change(m,3,0,0);
    u32 diff=d->buttons^d->prior_buttons;
    if(d->pending>122 || (!d->dx && !d->dy && !diff && !d->wheel)) return;
    d->mouse_x+=d->dx;d->mouse_y+=d->dy;
    if(m->input_change){
        if(d->dx) m->input_change(m,2,0,(u32)d->dx);
        if(d->dy) m->input_change(m,2,4,(u32)d->dy);
        for(u32 i=0;i<3;i++) if(diff&(1u<<i))
            m->input_change(m,2,12+i,d->buttons&(1u<<i)?128:0);
    }
    u32 pos=(u16)d->mouse_x|((u32)d->mouse_y<<16);
    u32 buttons=(d->buttons&1)|((d->buttons&2)<<3)|((d->buttons&4)>>1);
    RAWINPUT r={0};
    r.data.mouse.lLastX=d->dx;r.data.mouse.lLastY=d->dy;
    if(!(d->no_legacy&1) && (d->dx || d->dy)) post(d,WM_MOUSEMOVE,buttons,pos);
    for(u32 i=0;i<3;i++) if(diff&(1u<<i)){
        static const u32 msgs[]={WM_LBUTTONDOWN,WM_MBUTTONDOWN,WM_RBUTTONDOWN};
        static const u32 bit[]={0,4,2};
        u32 up=!(d->buttons&(1u<<i));
        r.data.mouse.usButtonFlags|=(USHORT)(1u<<(bit[i]+up));
        if(!(d->no_legacy&1)) post(d,msgs[i]+up,buttons,pos);
    }
    if(d->wheel){
        s32 at[2],turn=120*d->wheel;
        w_client(d,d->window,at);
        r.data.mouse.usButtonFlags|=RI_MOUSE_WHEEL;r.data.mouse.usButtonData=(USHORT)turn;
        if(!(d->no_legacy&1)) post(d,WM_MOUSEWHEEL,(u32)turn<<16|buttons,
                                   (u16)(d->mouse_x+at[0])|((u32)(d->mouse_y+at[1])<<16));
    }
    if(d->raw_mask&1) raw(m,&r,0);
    d->prior_buttons=d->buttons;d->dx=d->dy=d->wheel=0;
}
/* A zero recipient is input for the active window. Thread messages have
   no HWND. Posted messages retain their target even if focus changes. */
static int send_later(Machine *m,u64 hwnd,u32 msg,u64 w,u64 l)
{
    u32 index=m->d.pending;
    if(!post(&m->d,msg,w,l)){PUT(m->d.scratch+48,4,1816);return 0;}
    PUT(W_RECIPIENT(index),8,hwnd?hwnd:BAD64);return 1;
}
static void remove_msg(Machine *m,u32 i)
{
    Device *d=&m->d;
    d->pending--;
    u64 dest=W_RECIPIENT(i),n=8ull*(d->pending-i);
    if(n) memmove(M(dest,n),R(dest+8,n),n);
    PUT(W_RECIPIENT(d->pending),8,0);
    memmove(d->messages+i,d->messages+i+1,sizeof(Message)*(d->pending-i));
}
static u64 peek(Machine *m,int wait)
{
    Device *d=&m->d;
    w_pump_input(m);
    for(u32 i=0;i<d->pending;i++){
        Message p=d->messages[i];
        u64 target=GET(W_RECIPIENT(i),8);
        u64 hwnd=target==BAD64?0:target?target:d->window;
        if(p.msg!=WM_QUIT && ((A(1) && (A(1)==BAD64?hwnd!=0:A(1)!=hwnd)) ||
           ((U(2)||U(3)) && (p.msg<U(2) || p.msg>U(3))))) continue;
        u64 a=A(0);
        memset(M(a,48),0,48);PUT(a,8,hwnd);PUT(a+8,4,p.msg);
        PUT(a+16,8,p.w);PUT(a+24,8,p.l);PUT(a+32,4,p.ms);
        s32 at[2];
        w_client(d,hwnd,at);
        PUT(a+36,4,d->mouse_x+at[0]);PUT(a+40,4,d->mouse_y+at[1]);
        if(wait || (U(4)&PM_REMOVE)) remove_msg(m,i);
        return !wait || p.msg!=WM_QUIT;
    }
    if(wait){w_delay(m,1);m->yielded=3;}
    return 0;
}
static u64 raw_input(Machine *m,const char *name)
{
    Device *v=&m->d;
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
    if(IS("RegisterRawInputDevices")){
        if(!a || !b || c!=16 || b>64){PUT(v->scratch+48,4,87);return 0;}
        for(u32 i=0;i<b;i++){
            u64 r=a+16*i,flags=GET(r+4,4),target=GET(r+8,8);
            if(((flags&RIDEV_REMOVE) && target) || ((flags&RIDEV_INPUTSINK) && !target)){
                PUT(v->scratch+48,4,87);return 0;
            }
        }
        for(u32 i=0;i<b;i++){
            u64 r=a+16*i;
            u32 usage=(u32)GET(r+2,2),flags=(u32)GET(r+4,4);
            if(GET(r,2)!=1 || (usage!=2 && usage!=6)) continue;
            u32 bit=usage==2?1:2;
            PUT(W_RAW_TARGET(bit-1),8,GET(r+8,8));
            v->raw_mask=(v->raw_mask&~bit)|((flags&RIDEV_REMOVE)?0:bit);
            v->no_legacy=(v->no_legacy&~bit)|((flags&RIDEV_NOLEGACY)==RIDEV_NOLEGACY?bit:0);
        }
        return 1;
    }
    if(IS("GetRawInputDeviceList")){
        if(!b || c!=16){PUT(v->scratch+48,4,87);return BAD64;}
        u32 cap=(u32)GET(b,4);PUT(b,4,2);
        if(!a) return 0;
        if(cap<2){PUT(v->scratch+48,4,122);return BAD64;}
        PUT(a,8,1);PUT(a+8,8,0);PUT(a+16,8,2);PUT(a+24,8,1);return 2;
    }
    if(IS("GetRawInputDeviceInfoA") || IS("GetRawInputDeviceInfoW")){
        if((a!=1 && a!=2) || !d){PUT(v->scratch+48,4,d?6:87);return BAD64;}
        if(b!=RIDI_DEVICENAME && b!=RIDI_DEVICEINFO){PUT(v->scratch+48,4,87);return BAD64;}
        const char *label=a==1?"W64 Mouse":"W64 Keyboard";
        u32 size=b==RIDI_DEVICENAME?(u32)strlen(label)+1:sizeof(RID_DEVICE_INFO);
        u32 cap=(u32)GET(d,4);PUT(d,4,size);
        if(!c) return 0;
        if(cap<size){PUT(v->scratch+48,4,122);return BAD64;}
        if(b==RIDI_DEVICENAME){
            if(IS("GetRawInputDeviceInfoW")) for(u32 j=0;j<size;j++) PUT(c+2*j,2,label[j]);
            else memcpy(M(c,size),label,size);
        }
        else{
            RID_DEVICE_INFO info={0};info.cbSize=size;info.dwType=(DWORD)a-1;
            if(a==1) info.mouse.dwNumberOfButtons=3;
            else {info.keyboard.dwType=4;info.keyboard.dwNumberOfKeysTotal=104;}
            memcpy(M(c,size),&info,size);
        }
        return size;
    }
    if(IS("GetRawInputBuffer")){
        if(!b || c!=24) return BAD64;
        w_pump_input(m);
        u32 cap=(u32)GET(b,4),used=0,count=0;
        for(u32 i=0;i<v->pending;){
            Message *p=v->messages+i;
            if(p->msg!=WM_INPUT || p->l-0x57400000ull>=256){i++;continue;}
            u8 *r=v->packets[p->l-0x57400000ull];
            u32 size=r[4];
            if(!a){PUT(b,4,size);return 0;}
            if(size>cap-used){if(count) break;PUT(b,4,size);return BAD64;}
            memcpy(M(a+used,size),r,size);used+=size;count++;remove_msg(m,i);
        }
        if(!a) PUT(b,4,0);
        return count;
    }
    if(a-0x57400000ull>=256 || !d || U(4)!=24 || (b!=RID_HEADER && b!=RID_INPUT)) return BAD64;
    u8 *r=v->packets[a-0x57400000ull];
    u32 cap=(u32)GET(d,4),size=b==RID_HEADER?24:r[4];
    if(!r[4]) return BAD64;
    PUT(d,4,size);
    if(!c) return 0;
    if(cap<size){PUT(v->scratch+48,4,122);return BAD64;}
    memcpy(M(c,size),r,size);return size;
}

u32 w_usage(u32 code,int scan)
{
    u32 target=scan?code:make_code(code);
    for(u32 i=4;target && i<232;i++){
        Key k=key(i);
        if((k.scan|(k.extended?0xe000u:0))==target) return i;
    }
    return 0;
}
u32 w_vk(u32 code){return from_code(code,0);}
u64 w_messages(Machine *m,const char *name)
{
    Device *v=&m->d;
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
    if(strstr(name,"RawInput")) return raw_input(m,name);
    if(IS("GetDpiForWindow")) return w_windows(m,name);
    if(IS("AdjustWindowRectEx") || IS("AdjustWindowRect")){
        RECT *r=(RECT *)M(a,16);
        int edge=(b&WS_THICKFRAME)?8:(b&WS_BORDER)?1:0;
        r->left-=edge;r->right+=edge;r->bottom+=edge;
        r->top-=edge+((b&WS_CAPTION)==WS_CAPTION?23:0)+(c?19:0);return 1;
    }
    if(!strncmp(name,"RegisterClass",13) || strstr(name,"WindowLong")) return w_windows(m,name);
    if(IS("PeekMessageW") || IS("PeekMessageA")) return peek(m,0);
    if(IS("GetMessageW") || IS("GetMessageA")) return peek(m,1);
    if(IS("PostQuitMessage")){send_later(m,0,WM_QUIT,U(0),0);return 0;}
    if(IS("PostThreadMessageW")) return send_later(m,0,U(1),c,d);
    if(IS("PostMessageW") || IS("PostMessageA")) return send_later(m,a,U(1),c,d);
    if(IS("DispatchMessageW") || IS("DispatchMessageA"))
        return w_proc(v,GET(a,8))?w_call(m,w_proc(v,GET(a,8)),GET(a,8),GET(a+8,4),GET(a+16,8),GET(a+24,8)):0;
    if(IS("CallWindowProcW")) return a?w_call(m,a,b,c,d,A(4)):0;
    if(IS("SendMessageW") || IS("SendMessageA")) return w_proc(v,a)?w_call(m,w_proc(v,a),a,b,c,d):0;
    if(IS("TranslateMessage")){
        if(GET(a+8,4)!=WM_KEYDOWN) return 0;
        u32 text=w_character(v->keys,(u32)GET(a+16,8));
        if(text) send_later(m,GET(a,8),WM_CHAR,text,GET(a+24,8));
        return 1;
    }
    if(IS("MapVirtualKeyW") || IS("MapVirtualKeyA")){
        if(!b || b==4) return make_code(U(0))&(b?0xffffu:255u);
        if(b==2) return a<128?a:0;
        return from_code(U(0),b==3);
    }
    if(IS("GetKeyboardState")){w_pump_input(m);memcpy(M(a,256),v->keys,256);return 1;}
    /* Both key-state queries sample the same recorded guest event stream. */
    if(strstr(name,"KeyState")){w_pump_input(m);return a<256?(v->keys[a]&128)<<8|(v->keys[a]&1):0;}
    if(IS("GetQueueStatus")){w_pump_input(m);return v->pending?U(0)*65537u:0;}
    return 0;
}
