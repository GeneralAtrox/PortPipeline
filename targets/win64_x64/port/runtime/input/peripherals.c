/* One US layout, a mouse and a keyboard. Guest INPUT records pass through
   the same raw/legacy queues as recorded events, without polling the host. */
#include "extensions.h"
#include <windows.h>
typedef struct Hotkey {u64 hwnd;u32 id,mods,key;} Hotkey;
typedef struct Peripherals {
    u32 mouse,ime,opened;
    u64 touch,associated;
    Hotkey keys[32];
} Peripherals;

void w_hotkey(Machine *m,u32 vk,u32 repeat)
{
    u64 t=GET(m->d.scratch+W_EXTRAS,8);
    if(!t || !GET(t+8*X_INPUT,8)) return;
    Peripherals *s=extension(m,X_INPUT,sizeof *s);
    Device *d=&m->d;
    u8 *v=d->keys;
    u32 mods=(v[VK_MENU]>>7)|((v[VK_CONTROL]>>7)<<1)|((v[VK_SHIFT]>>7)<<2)|
             (((v[VK_LWIN]|v[VK_RWIN])>>7)<<3);
    for(int i=0;i<32 && d->pending<128;i++){
        Hotkey *h=s->keys+i;
        if(vk!=h->key || (h->mods&15)!=mods || (repeat && (h->mods&MOD_NOREPEAT))) continue;
        Message *p=d->messages+d->pending++;
        p->ms=d->ms;p->msg=WM_HOTKEY;p->w=h->id;p->l=mods|(vk<<16);
    }
}
static u64 send_input(Machine *m)
{
    Device *d=&m->d;
    if(!A(1) || U(2)!=sizeof(INPUT) || !U(0)) return failed(m,87);
    w_drain_input(m);
    u32 i;
    for(i=0;i<U(0);i++){
        if(d->pending>121){failed(m,1816);break;}
        INPUT in;
        memcpy(&in,R(A(1)+sizeof in*i,sizeof in),sizeof in);
        if(in.type==INPUT_KEYBOARD){
            KEYBDINPUT k=in.ki;
            u32 flags=k.dwFlags;
            if(flags&KEYEVENTF_UNICODE){
                Message *p=d->messages+d->pending++;
                p->msg=flags&KEYEVENTF_KEYUP?WM_KEYUP:WM_KEYDOWN;
                p->ms=d->ms;p->w=VK_PACKET;p->l=1|((u32)k.wScan<<16);
                if(!(flags&KEYEVENTF_KEYUP)){
                    p=d->messages+d->pending++;p->ms=d->ms;p->msg=WM_CHAR;p->w=k.wScan;p->l=1;
                }
                continue;
            }
            u32 usage=flags&KEYEVENTF_SCANCODE?
                w_usage(k.wScan|((flags&KEYEVENTF_EXTENDEDKEY)?0xe000u:0),1):w_usage(k.wVk,0);
            if(!usage){failed(m,87);break;}
            w_event(m,usage,!(flags&KEYEVENTF_KEYUP));
        }else if(in.type==INPUT_MOUSE){
            MOUSEINPUT p=in.mi;
            u32 f=p.dwFlags;
            if(f&(MOUSEEVENTF_XDOWN|MOUSEEVENTF_XUP|MOUSEEVENTF_HWHEEL)){failed(m,50);break;}
            if(f&MOUSEEVENTF_MOVE){
                d->dx=p.dx;d->dy=p.dy;
                if(f&MOUSEEVENTF_ABSOLUTE){
                    d->dx=(s32)((u16)p.dx*(u64)(d->width?d->width:1280)/65536)-d->mouse_x;
                    d->dy=(s32)((u16)p.dy*(u64)(d->height?d->height:720)/65536)-d->mouse_y;
                }
            }
            if(f&MOUSEEVENTF_WHEEL) d->wheel=(s32)p.mouseData/120;
            static const u32 bits[]={1,4,2};
            for(u32 j=0;j<3;j++){
                if(f&(2u<<(2*j))) d->buttons|=bits[j];
                if(f&(4u<<(2*j))) d->buttons&=~bits[j];
            }
        }else{failed(m,87);break;}
        w_drain_input(m);
    }
    return i;
}
static u64 key_name(Machine *m)
{
    u32 code=(U(0)>>16)&255;
    u32 vk=w_vk(code|((U(0)&0x1000000)?0xe000u:0));
    wchar_t text[32]={0};
    if(!vk || !A(1) || (s32)U(2)<1) return 0;
    static const struct {u32 vk;const wchar_t *text;} labels[]={
        {8,L"Backspace"},{9,L"Tab"},{13,L"Enter"},{16,L"Shift"},{17,L"Ctrl"},{18,L"Alt"},
        {27,L"Esc"},{32,L"Space"},{37,L"Left"},{38,L"Up"},{39,L"Right"},{40,L"Down"},
        {45,L"Insert"},{46,L"Delete"},{36,L"Home"},{35,L"End"}};
    for(u32 j=0;j<ARRAYSIZE(labels);j++) if(labels[j].vk==vk) wcscpy(text,labels[j].text);
    if(vk>=VK_F1 && vk<=VK_F12) swprintf(text,32,L"F%u",vk-VK_F1+1);
    if(!text[0]){
        u8 keys[256]={0};
        text[0]=(wchar_t)(vk>='A' && vk<='Z'?vk:w_character(keys,vk));
    }
    u32 n=(u32)wcslen(text);
    if(n>=U(2)) n=U(2)-1;
    memcpy(M(A(1),n*2),text,n*2);PUT(A(1)+n*2,2,0);return n;
}
static u32 context(Peripherals *s,u64 a)
{
    return a-0x494d0000<32?s->ime&(1u<<(a&31)):0;
}
static u64 ime(Machine *m,Peripherals *s,const char *name)
{
    u64 a=A(0),b=A(1);
    if(IS("ImmCreateContext")){
        for(u32 j=0;j<32;j++) if(!(s->ime&(1u<<j))){s->ime|=1u<<j;return 0x494d0000+j;}
        return failed(m,8);
    }
    if(IS("ImmGetDescriptionW") || IS("ImmGetIMEFileNameW") || IS("ImmGetProperty")) return 0;
    if(IS("ImmGetContext") || IS("ImmReleaseContext") || !strncmp(name,"ImmAssociate",12)){
        if(!a || a!=m->d.window) return failed(m,1400);
        u64 old=s->associated;
        if(IS("ImmGetContext")) return old;
        if(IS("ImmReleaseContext")) return b && b==old;
        if(b && !context(s,b)) return failed(m,6);
        s->associated=b;return IS("ImmAssociateContext")?old:1;
    }
    u32 bit=context(s,a);
    if(!bit) return failed(m,6);
    if(IS("ImmDestroyContext")){
        s->ime&=~bit;s->opened&=~bit;
        if(a==s->associated) s->associated=0;
    }else if(IS("ImmSetOpenStatus")) s->opened=(s->opened&~bit)|(b?bit:0);
    else{if(b) PUT(b,4,0);if(A(2)) PUT(A(2),4,0);}
    return 1;
}
u64 w_peripherals(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1);
    if(IS("GetRawInputDeviceInfoW")) return w_messages(m,name);
    if(IS("MapVirtualKeyExA")) return w_messages(m,"MapVirtualKeyA");
    if(IS("GetKeyNameTextW")) return key_name(m);
    if(IS("GetKeyboardLayoutNameW")){if(!a) return failed(m,87);memcpy(M(a,18),L"00000409",18);return 1;}
    if(IS("GetKeyboardLayoutList")){if(a && b) PUT(b,8,0x4090409);return 1;}
    if(IS("ActivateKeyboardLayout")) return a<=1 || a==0x4090409?0x4090409:failed(m,87);
    if(IS("VkKeyScanExW")){
        u8 keys[256]={0};
        for(u32 vk=1;vk<256;vk++) for(u32 shift=0;shift<=1;shift++){
            keys[VK_SHIFT]=(u8)(128*shift);
            if((u16)a && !(vk>=VK_NUMPAD0 && vk<=VK_DIVIDE) && w_character(keys,vk)==(u16)a) return vk|(shift<<8);
        }
        return 0xffff;
    }
    if(IS("SendInput")) return send_input(m);
    if(IS("HidP_MaxDataListLength")) return 0;
    if(!strncmp(name,"HidP_",5)) return 0xc0110001; /* No preparsed HID reports. */
    if(!strncmp(name,"HidD_",5) || strstr(name,"TouchInput")) return failed(m,6);
    if(IS("GetPointerPenInfo") || IS("GetPointerTouchInfo")) return failed(m,87);
    if(IS("DragDetect")) return 0;
    Peripherals *s=extension(m,X_INPUT,sizeof *s);
    if(!s) return failed(m,8);
    if(!strncmp(name,"Imm",3)) return ime(m,s,name);
    if(IS("EnableMouseInPointer")){
        u32 mode=a?2:1;
        if(s->mouse && s->mouse!=mode) return failed(m,5);
        s->mouse=mode;return 1;
    }
    if(IS("IsMouseInPointerEnabled")) return s->mouse==2;
    if(a && a!=m->d.window) return failed(m,1400);
    if(IS("RegisterTouchWindow")){
        if(!a || (b&~3ull)) return failed(m,87);
        s->touch=a;return 1;
    }
    Hotkey *free_slot=NULL;
    for(int i=0;i<32;i++){
        Hotkey *h=s->keys+i;
        if(!h->key){free_slot=h;continue;}
        if(IS("UnregisterHotKey")){
            if(h->hwnd==a && h->id==U(1)){h->key=0;return 1;}
        }else if(h->key==U(3) && (h->mods&15)==(U(2)&15)) return failed(m,1409);
    }
    if(IS("UnregisterHotKey")) return failed(m,1419);
    if(!free_slot || !U(3) || U(3)>255) return failed(m,87);
    free_slot->hwnd=a;free_slot->id=U(1);free_slot->mods=U(2);free_slot->key=U(3);return 1;
}
