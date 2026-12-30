#include "w64.h"
#include <windows.h>

static u32 key(u32 sc)
{
    if(sc>=4 && sc<=29) return sc-4+'a';
    if(sc>=30 && sc<=39) return (sc-29)%10+'0';
    if(sc>=40 && sc<=44) return (u32)"\r\033\b\t "[sc-40];
    return 0x40000000|sc;
}

static void sort_guest(Machine *m,u64 p,u64 count,u64 size,u64 cmp)
{
    if(!size || count>CAP64/size) return;
    u8 *v=M(p,count*size);
    for(u64 i=1;i<count;i++){
        for(u64 j=i;j>0;j--){
            u64 a=p+(j-1)*size;
            if((int)w_call(m,cmp,a,a+size,0,0)<=0) break;
            for(u64 k=(j-1)*size;k<j*size;k++){
                u8 tmp=v[k];v[k]=v[k+size];v[k+size]=tmp;
            }
        }
    }
}

u64 w_sdl2(Machine *m,const char *name)
{
    Device *d=&m->d;
    u64 a=A(0),b=A(1);
#ifdef W64_JOYSTICKS
    if(!strncmp(name,"SDL_Joystick",12) || !strncmp(name,"SDL_Haptic",10) ||
       !strncmp(name,"SDL_GameController",18) || IS("SDL_IsGameController") || IS("SDL_NumJoysticks"))
        return w_joysticks(m,name);
#endif
    if(IS("SDL_GetVersion")){PUT(a,1,2);PUT(a+1,2,30);return 0;}
    if(IS("SDL_GetError") || IS("SDL_GetKeyName")) return d->scratch+128;
    if(IS("SDL_GetPrefPath")) return w_copy(m,"G:\\",4);
    if(IS("SDL_GetTicks")) return d->ms++;
    if(IS("SDL_Delay")){w_delay(m,U(0));return 0;}
    if(IS("SDL_SetHint") || IS("SDL_SetHintWithPriority")) return 1;
    if(IS("SDL_CreateMutex") || IS("SDL_CreateCond")) return w_alloc(m,8);
    if(IS("SDL_DestroyMutex") || IS("SDL_DestroyCond")){w_free(m,a);return 0;}
    if(IS("SDL_CreateThread")) return w_spawn(m,a,A(2));
    if(IS("SDL_WaitThread")){
        for(int j=0;j<1024 && !GET(a,4);j++) w_delay(m,1);
        if(b) PUT(b,4,GET(a+8,4));
        return 0;
    }
    if(IS("SDL_CondSignal")){PUT(a,4,1);return 0;}
    if(IS("SDL_CondWait")){
        if(!GET(a,4)) w_delay(m,1);
        PUT(a,4,0);return 0;
    }
    if(IS("SDL_qsort")){sort_guest(m,a,b,A(2),A(3));return 0;}
    if(IS("SDL_iconv_string")){
        if(!_stricmp(STR(a),"UTF-8") && !_stricmp(STR(b),"UTF-16LE")){
            u64 n=A(3)/2;
            if(!n || n>CAP64/4) return 0;
            const wchar_t *src=(wchar_t *)R(A(2),2*n);
            int need=WideCharToMultiByte(CP_UTF8,0,src,(int)n,NULL,0,NULL,NULL);
            u64 dest=w_alloc(m,(u32)need+1);
            if(!dest || !need) return 0;
            WideCharToMultiByte(CP_UTF8,0,src,(int)n,(char *)M(dest,need),need,NULL,NULL);
            return dest;
        }
        return 0;
    }
    if(IS("SDL_free") || IS("SDL_memcpy") || IS("SDL_strlen") || IS("SDL_wcslen")) return w_core(m,name);
    if(IS("SDL_GetKeyFromScancode")) return key(U(0));
    if(IS("SDL_PumpEvents") || IS("SDL_PollEvent") || IS("SDL_WaitEvent") || IS("SDL_PeepEvents")){
        if(m->pump) m->pump(m);
        if(IS("SDL_PumpEvents") || d->first==d->last) return 0;
        u32 e=d->queue[d->first%64],sc=e&0xffff;
        u32 kind=e>>16?0x300:0x301;
        if(IS("SDL_PeepEvents") && (kind<U(3) || kind>U(4))) return 0;
        if(a){
            memset(M(a,56),0,56);PUT(a,4,kind);PUT(a+4,4,d->ms);PUT(a+8,4,1);
            PUT(a+12,1,e>>16);PUT(a+16,4,sc);PUT(a+20,4,key(sc));
            if(!IS("SDL_PeepEvents") || U(2)==2) d->first++;
        }
        return 1;
    }
    if(IS("SDL_GetMouseState") || IS("SDL_GetRelativeMouseState")){
        if(a) PUT(a,4,d->dx);
        if(b) PUT(b,4,d->dy);
        if(IS("SDL_GetRelativeMouseState")) d->dx=d->dy=0;
        return d->buttons;
    }
    if(IS("SDL_ShowSimpleMessageBox")){fprintf(stderr,"%s\n",STR(A(2)));return 0;}
    if(!strncmp(name,"Mix_",4) || strstr(name,"Audio") || IS("src_simple")) return w_sound(m,name);
    if(!strncmp(name,"SDL_",4)) return w_video(m,name);
    if(!strncmp(name,"png_",4)) return w_png(m,name);
    /* No SoundFont or MIDI device. FluidSynth factories return NULL. */
    return 0;
}
