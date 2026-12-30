/* SDL 2 ABI only. One logical joystick per recorded seat. A left/right
   effect is two motor strengths and a duration, not a host effect handle. */
#include "extensions.h"
#include "base.h"
#include <ctype.h>
enum { LEFT_RIGHT=1<<2,GAIN=1<<12,NEFFECTS=8 };
typedef struct Effect {u32 length;u16 low,high;u32 used,playing;u64 until;} Effect;
typedef struct Pad {
    u64 joy,haptic,label;
    u32 refs,gain,rumble;
    u64 until;
    Effect fx[NEFFECTS];
} Pad;
typedef struct Pads {Pad pad[4];u32 events;} Pads;
static u64 error(Machine *m)
{
    static const char msg[]="No such SDL2 device or effect";
    memcpy(M(m->d.scratch+128,sizeof msg),msg,sizeof msg);return BAD64;
}
static void update(Machine *m,Pad *p,u32 j)
{
    u32 motors=m->d.ms<p->until?p->rumble:0;
    for(int i=0;i<NEFFECTS;i++){
        Effect *f=p->fx+i;
        if(f->playing && m->d.ms>=f->until) f->playing=0;
        if(f->playing) motors=(f->low*p->gain/100)|((f->high*p->gain/100)<<16);
    }
    m->d.rumble[j]=motors;
}
void w_pad_tick(Machine *m)
{
    u64 t=GET(m->d.scratch+W_EXTRAS,8);
    if(!t || !GET(t+8*X_PADS,8)) return;
    Pads *s=extension(m,X_PADS,sizeof *s);
    for(u32 j=0;j<4;j++) if(s->pad[j].refs) update(m,s->pad+j,j);
}
static u64 haptic(Machine *m,Pad *p,const char *name)
{
    u32 id=U(1);
    if(IS("SDL_HapticClose")){
        w_free(m,p->haptic);p->haptic=0;memset(p->fx,0,sizeof p->fx);p->until=0;return 0;
    }
    if(IS("SDL_HapticQuery")) return LEFT_RIGHT|GAIN;
    if(IS("SDL_HapticNumEffects") || IS("SDL_HapticNumEffectsPlaying")) return NEFFECTS;
    if(IS("SDL_HapticSetGain")){if(id>100) return error(m);p->gain=id;return 0;}
    if(IS("SDL_HapticSetAutocenter")) return error(m);
    if(IS("SDL_HapticRumbleInit")) return 0;
    if(IS("SDL_HapticRumblePlay")){
        float strength;
        memcpy(&strength,&m->cpu.ymm[1],4);
        if(!(strength>=0 && strength<=1)) return error(m);
        p->rumble=(u32)(strength*65535)*65537u;p->until=(u64)m->d.ms+U(2);return 0;
    }
    if(IS("SDL_HapticNewEffect") || IS("SDL_HapticUpdateEffect")){
        int create=IS("SDL_HapticNewEffect");
        u64 desc=create?A(1):A(2);
        if(!desc || GET(desc,2)!=LEFT_RIGHT) return error(m);
        if(create){for(id=0;id<NEFFECTS && p->fx[id].used;id++){}}
        if(id>=NEFFECTS || (!create && !p->fx[id].used)) return error(m);
        Effect *f=p->fx+id;
        f->used=1;f->length=(u32)GET(desc+4,4);f->low=(u16)GET(desc+8,2);f->high=(u16)GET(desc+10,2);
        return create?id:0;
    }
    if(id>=NEFFECTS || !p->fx[id].used) return error(m);
    Effect *f=p->fx+id;
    if(IS("SDL_HapticRunEffect")){
        f->playing=1;
        f->until=f->length==UINT32_MAX || U(2)==UINT32_MAX?BAD64:(u64)m->d.ms+(u64)f->length*U(2);
    }else if(IS("SDL_HapticStopEffect")) f->playing=0;
    else if(IS("SDL_HapticDestroyEffect")) memset(f,0,sizeof *f);
    else return error(m);
    return 0;
}
static u32 seat(u32 mask,u32 index)
{
    for(u32 i=0;i<4;i++) if((mask&(1u<<i)) && !index--) return i;
    return 4;
}
static int owner(Pads *s,u64 handle,int haptic)
{
    for(int j=0;handle && j<4;j++)
        if((haptic?s->pad[j].haptic:s->pad[j].joy)==handle) return j;
    return 4;
}
u64 w_joysticks(Machine *m,const char *name)
{
    Pads *s=extension(m,X_PADS,sizeof *s);
    if(!s) return error(m);
    HostPad pads[HOST_PADS]={0};
    u32 mask=0;
#ifdef W64_JOYSTICKS
    mask=host_pads_read(pads)&15;
#endif
    u64 a=A(0),b=A(1);
    if(IS("SDL_NumJoysticks")) return __popcnt(mask);
    if(IS("SDL_IsGameController") || IS("SDL_GameControllerTypeForIndex")) return seat(mask,U(0))<4;
    if(IS("SDL_JoystickGetDeviceInstanceID")){
        u32 j=seat(mask,U(0));return j<4?j+1:error(m);
    }
    if(IS("SDL_JoystickOpen") || IS("SDL_GameControllerOpen")){
        u32 j=seat(mask,U(0));if(j>=4) return 0;
        Pad *p=s->pad+j;
        if(!p->joy){p->joy=w_alloc(m,8);p->gain=100;}
        if(p->joy) p->refs++;
        return p->joy;
    }
    if(IS("SDL_GameControllerEventState") || IS("SDL_JoystickEventState")){
        if(U(0)<=1) s->events=!U(0);
        return !s->events;
    }
    /* A 16-byte GUID is returned through the hidden first argument on x64. */
    if(IS("SDL_JoystickGetGUIDString")){
        static const char digits[]="0123456789abcdef";
        if(!a || !b || (s32)U(2)<1) return 0;
        u32 n=U(2)>32?32:U(2)-1;
        for(u32 i=0;i<n;i++) PUT(b+i,1,digits[(GET(a+i/2,1)>>(i&1?0:4))&15]);
        PUT(b+n,1,0);return 0;
    }
    if(IS("SDL_JoystickGetGUIDFromString")){
        if(!a) return 0;
        memset(M(a,16),0,16);
        const char *text=b?STR(b):"";
        for(u32 j=0;j<16;j++){
            int high=tolower((u8)text[2*j]);
            if(!isxdigit(high)) break;
            int low=tolower((u8)text[2*j+1]);
            if(!isxdigit(low)) break;
            PUT(a+j,1,16*(high<='9'?high-'0':high-'a'+10)+(low<='9'?low-'0':low-'a'+10));
        }
        return a;
    }
    if(IS("SDL_JoystickGetGUID") || IS("SDL_JoystickGetDeviceGUID")){
        if(!a) return 0;
        u32 j=IS("SDL_JoystickGetGUID")?(u32)owner(s,b,0):seat(mask,U(1));
        memset(M(a,16),0,16);
        if(j<4) memcpy(M(a,16),"W64 Recorded Pad",16);
        return a;
    }
    int h=!strncmp(name,"SDL_Haptic",10) && !IS("SDL_HapticOpenFromJoystick");
    u32 j=(u32)owner(s,a,h);
    int attached=j<4 && (mask&(1u<<j));
    if(IS("SDL_JoystickGetAttached") || IS("SDL_JoystickHasRumble")) return attached;
    if(IS("SDL_GameControllerHasSensor") || IS("SDL_JoystickHasLED") ||
       IS("SDL_JoystickHasRumbleTriggers") || IS("SDL_JoystickGetVendor") ||
       IS("SDL_JoystickGetProduct")) return 0;
    if(IS("SDL_JoystickGetType")) return attached?1:0;
    if(IS("SDL_JoystickIsHaptic")) return attached?1:error(m);
    if(IS("SDL_GameControllerMapping")) return 0;
    if(IS("SDL_JoystickCurrentPowerLevel")) return attached?4:BAD64;
    if(j>=4) return strstr(name,"Name") || strstr(name,"Open") || IS("SDL_GameControllerGetJoystick")?0:error(m);
    Pad *p=s->pad+j;
    if(IS("SDL_JoystickClose") || IS("SDL_GameControllerClose")){
        if(!--p->refs){
            w_free(m,p->joy);w_free(m,p->haptic);w_free(m,p->label);
            memset(p,0,sizeof *p);m->d.rumble[j]=0;
        }
        return 0;
    }
    if(!attached && !IS("SDL_HapticClose"))
        return strstr(name,"Name") || strstr(name,"Open") || IS("SDL_GameControllerGetJoystick")?0:error(m);
    if(h){u64 result=haptic(m,p,name);update(m,p,j);return result;}
    if(IS("SDL_JoystickName") || IS("SDL_GameControllerName")){
        if(!p->label) p->label=w_copy(m,"W64 Recorded Pad",17);
        return p->label;
    }
    if(IS("SDL_GameControllerGetJoystick")) return p->joy;
    if(IS("SDL_JoystickInstanceID")) return j+1;
    if(IS("SDL_HapticOpenFromJoystick")){
        if(!p->haptic) p->haptic=w_alloc(m,8);
        return p->haptic;
    }
    if(IS("SDL_JoystickNumBalls")) return 0;
    if(IS("SDL_JoystickNumAxes")) return 6;
    if(IS("SDL_JoystickNumButtons")) return 15;
    if(IS("SDL_JoystickNumHats")) return 1;
    if(IS("SDL_JoystickGetAxis") || IS("SDL_GameControllerGetAxis")){
        s8 x=0,y=0;
#ifdef W64_JOYSTICKS
        host_pad_right_stick(j,&x,&y);
#endif
        s32 axes[]={pads[j].x*256,pads[j].y*256,x*256,y*256,pads[j].l*128,pads[j].r*128};
        return b<6?(u16)axes[b]:0;
    }
    if(IS("SDL_JoystickGetButton") || IS("SDL_GameControllerGetButton")){
        static const u32 buttons[]={HOST_PAD_A,HOST_PAD_B,HOST_PAD_X,HOST_PAD_Y,HOST_PAD_BACK,0,
            HOST_PAD_START,HOST_PAD_L3,HOST_PAD_R3,HOST_PAD_LB,HOST_PAD_RB,HOST_PAD_UP,HOST_PAD_DOWN,
            HOST_PAD_LEFT,HOST_PAD_RIGHT};
        return b<15 && (pads[j].buttons&buttons[b]);
    }
    if(IS("SDL_JoystickGetHat")){
        u32 v=pads[j].buttons;
        return !!(v&HOST_PAD_UP)+2*!!(v&HOST_PAD_RIGHT)+4*!!(v&HOST_PAD_DOWN)+8*!!(v&HOST_PAD_LEFT);
    }
    if(IS("SDL_JoystickRumble") || IS("SDL_GameControllerRumble")){
        p->rumble=(u16)b|(U(2)<<16);p->until=(u64)m->d.ms+U(3);update(m,p,j);return 0;
    }
    /* No trackball, sensors, trigger motors, LED or vendor effect transport. */
    return error(m);
}
