/* Sample the base's recorded pads. Keep packet numbers and COM identity in RAM. */
#include "base.h"
#include "w64.h"

u64 w_direct(Machine *,int);
static s16 axis(int x){return (s16)(x==128?32767:x*256);}
static u64 controller(Machine *m,const char *name)
{
    static const u32 button[]={HOST_PAD_UP,HOST_PAD_DOWN,HOST_PAD_LEFT,HOST_PAD_RIGHT,
        HOST_PAD_START,HOST_PAD_BACK,HOST_PAD_L3,HOST_PAD_R3,HOST_PAD_LB,HOST_PAD_RB,0,0,
        HOST_PAD_A,HOST_PAD_B,HOST_PAD_X,HOST_PAD_Y};
    u32 j=U(0);
    if(IS("Enable")){
        m->d.pad_disabled=!j;
        if(!j) memset(m->d.rumble,0,sizeof m->d.rumble);
        return 0;
    }
    HostPad pad[HOST_PADS]={0};
    if(j>=4 || !(host_pads_read(pad)&(1u<<j))) return 1167;
    if(IS("GetKeystroke")) return A(2)?4306:87; /* ERROR_EMPTY, no key events queued. */
    if(IS("GetAudioDeviceIds")){
        if(!A(2) || !A(4)) return 87;
        PUT(A(2),4,0);PUT(A(4),4,0);return 0;
    }
    if(IS("GetDSoundAudioDeviceGuids")){
        if(!A(1) || !A(2)) return 87;
        memset(M(A(1),16),0,16);memset(M(A(2),16),0,16);return 0;
    }
    u64 out=IS("GetState")?A(1):A(2);
    if(IS("SetState")){
        if(!A(1)) return 87;
        m->d.rumble[j]=m->d.pad_disabled?0:(u32)GET(A(1),4);
        return 0;
    }
    if(!out) return 87;
    if(IS("GetCapabilities")){
        memset(M(out,20),0,20);PUT(out,2,0x101);PUT(out+4,2,0xf3ff);
        PUT(out+6,2,65535);PUT(out+8,8,0x7fff7fff7fff7fffull);PUT(out+16,4,0xffffffffu);return 0;
    }
    if(IS("GetBatteryInformation")){PUT(out,2,1);return 0;}
    u64 state=m->d.scratch+320+16ull*j;
    HostPad p=pad[j];
    u16 bits=0;
    for(u32 i=0;i<16;i++) if(button[i]&p.buttons) bits|=(u16)(1u<<i);
    s8 rx=0,ry=0;host_pad_right_stick(j,&rx,&ry);
    u16 values[]={bits,(u16)(p.l|(p.r<<8)),(u16)axis(p.x),(u16)axis(-p.y),
                  (u16)axis(rx),(u16)axis(-ry)};
    if(m->d.pad_disabled) memset(values,0,sizeof values);
    if(!GET(state,4) || memcmp(R(state+4,12),values,12)){
        PUT(state,4,GET(state,4)+1);
        memcpy(M(state+4,12),values,12);
    }
    memmove(M(out,16),R(state,16),16);return 0;
}

u64 w_input(Machine *m,const char *name)
{
    if(!strncmp(name,"XInput",6)) return controller(m,name+6);
    if(!strncmp(name,"DirectInput",11) && !strcmp(name+11,"8Create")) return w_direct(m,0);
    if(IS("@dispatch")) return w_direct(m,1);
    if(!strncmp(name,"HidP_",5)) return 0xc0110001; /* invalid preparsed data */
    if(IS("HidD_GetPreparsedData") && A(1)) PUT(A(1),8,0);
    PUT(m->d.scratch+48,4,6);return 0;
}
