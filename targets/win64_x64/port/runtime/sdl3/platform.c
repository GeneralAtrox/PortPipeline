#include "w64.h"

u64 w_streams(Machine *,const char *);
u64 w_sync(Machine *,const char *);

static u32 key(u32 sc)
{
    if(sc>=4 && sc<=29) return sc-4+'a';
    if(sc>=30 && sc<=39) return (sc-29)%10+'0';
    if(sc>=40 && sc<=44) return (u32)"\r\033\b\t "[sc-40];
    if(sc>=45 && sc<=56) return (u32)"-=[]\\#;'`,./"[sc-45];
    return 0x40000000|sc;
}

static void number(Machine *m,u64 dest,s32 value)
{
    float f=(float)value;
    if(dest) memcpy(M(dest,4),&f,4);
}

static u64 poll(Machine *m,u64 a)
{
    Device *d=&m->d;
    if(m->pump) m->pump(m);
    for(;;){
        u32 diff=d->prior_buttons^d->buttons;
        if(d->first==d->last && !diff && !d->dx && !d->dy) return 0;
        if(!a) return 1;
        memset(M(a,128),0,128);PUT(a+8,8,1000000ull*d->ms);PUT(a+16,4,1);
        if(d->first!=d->last){
            u32 e=d->queue[d->first++%64],sc=e&65535;
            PUT(a,4,e>>16?0x300:0x301);PUT(a+24,4,sc);PUT(a+28,4,key(sc));PUT(a+36,1,e>>16);
        }else if(diff){
            u32 i=0;while(!(diff&(1u<<i))) ++i;
            u32 pressed=(d->buttons>>i)&1;
            d->prior_buttons^=1u<<i;PUT(a,4,pressed?0x401:0x402);
            PUT(a+24,1,i+1);PUT(a+25,1,pressed);PUT(a+26,1,1);
            number(m,a+28,d->mouse_x);number(m,a+32,d->mouse_y);
        }else{
            if(!d->relative){d->mouse_x+=d->dx;d->mouse_y+=d->dy;}
            PUT(a,4,0x400);PUT(a+24,4,d->buttons);
            number(m,a+28,d->mouse_x);number(m,a+32,d->mouse_y);
            number(m,a+36,d->dx);number(m,a+40,d->dy);d->dx=d->dy=0;
        }
        if(!d->filter || w_call(m,d->filter,d->filter_arg,a,0,0)) return 1;
    }
}

static u64 display(Machine *m,const char *name)
{
    Device *d=&m->d;
    u64 a=A(0),b=A(1),c=A(2);
    if(!d->mode){
        const u32 mode[]={1,0x16362004,1280,720,0x3f800000,0x42700000,60,1,0,0};
        d->mode=w_copy(m,mode,sizeof mode);
    }
    if(IS("SDL_GetPrimaryDisplay") || IS("SDL_GetDisplayForWindow")) return 1;
    if(IS("SDL_GetDesktopDisplayMode") || IS("SDL_GetCurrentDisplayMode")) return a==1?d->mode:0;
    if(IS("SDL_GetFullscreenDisplayModes")){
        if(a!=1) return 0;
        u64 list=w_alloc(m,16);
        PUT(list,8,d->mode);if(b) PUT(b,4,1);return list;
    }
    if(IS("SDL_CreateWindow")){
        if(!b || !c || b>8192 || c>8192) return 0;
        d->window=0x57490001;d->ww=(u32)b;d->wh=(u32)c;d->video_flags=A(3)|0x600;
        return d->window;
    }
    if(!a || a!=d->window) return 0;
    if(IS("SDL_DestroyWindow")){d->window=0;return 0;}
    if(IS("SDL_GetWindowSize") || IS("SDL_GetWindowSizeInPixels")){
        if(b) PUT(b,4,d->ww);
        if(c) PUT(c,4,d->wh);
    }
    if(IS("SDL_SetWindowSize")){
        if(!b || !c || b>8192 || c>8192) return 0;
        d->ww=(u32)b;d->wh=(u32)c;
    }
    if(IS("SDL_GetWindowFlags")) return d->video_flags;
    if(IS("SDL_GetWindowProperties")) return 1;
    if(IS("SDL_GetWindowPixelFormat")) return 0x16362004;
    if(IS("SDL_GetWindowFullscreenMode")) return d->fullscreen;
    if(IS("SDL_SetWindowFullscreenMode")) d->fullscreen=b;
    if(IS("SDL_SetWindowFullscreen")) d->video_flags=(d->video_flags&~1ull)|(b&1);
    if(IS("SDL_SetWindowBordered")) d->video_flags=(d->video_flags&~16ull)|(b?0:16);
    if(IS("SDL_SetWindowRelativeMouseMode")) d->relative=U(1);
    if(IS("SDL_ShowWindow")) d->video_flags&=~8ull;
    return 1;
}

u64 w_sdl3(Machine *m,const char *symbol)
{
    if(strncmp(symbol,"SDL_",4)) return 0;
    const char *name=symbol+4;
    Device *d=&m->d;
    u64 a=A(0),b=A(1);
    if(IS("RunApp")){
        m->cpu.rip=A(2);m->cpu.rcx=d->argc;m->cpu.rdx=d->argv;return 0;
    }
    if(IS("Init") || IS("InitSubSystem") || IS("HasSSE") || IS("HasSSE2")) return 1;
    if(IS("GetVersion")) return 3002000;
    if(IS("GetNumLogicalCPUCores")) return 2;
    if(IS("GetPerformanceFrequency")) return 1000000;
    if(IS("GetPerformanceCounter")) return w_tick_us(d);
    if(IS("Delay")){w_delay(m,U(0));return 0;}
    if(IS("GetError")) return d->scratch+128;
    if(IS("free")){w_free(m,a);return 0;}
    if(IS("GetPrefPath")) return w_copy(m,"G:\\",4);
    if(IS("GetCurrentVideoDriver")) return w_copy(m,"windows",8);
    if(IS("GetScancodeName") || IS("GetKeyName")){
        u32 code=IS("GetScancodeName")?key(U(0)):U(0);
        PUT(d->scratch+160,2,code<128?code:0);return d->scratch+160;
    }
    if(IS("PollEvent")) return poll(m,a);
    if(IS("PumpEvents")){if(m->pump) m->pump(m);return 0;}
    if(IS("GetMouseState")){number(m,a,d->mouse_x);number(m,b,d->mouse_y);return d->buttons;}
    if(IS("SetEventFilter")){d->filter=a;d->filter_arg=b;return 0;}
    if(IS("GetEventFilter")){
        if(a) PUT(a,8,d->filter);
        if(b) PUT(b,8,d->filter_arg);
        return d->filter!=0;
    }
    if(IS("LoadObject")) return w_module(m,a);
    if(IS("LoadFunction")) return w_lookup(m,a,b);
    if(!strncmp(name,"Vulkan_",7)) return m->vk_service?m->vk_service(m,symbol):0;
    if(IS("GetPointerProperty") || IS("GetBooleanProperty")) return A(2);
    if(IS("CreateProperties") || IS("CreateSystemCursor")) return 1;
    if(IS("GetPreferredLocales") || IS("GetJoysticks")){if(a) PUT(a,4,0);return 0;}
    if(IS("ShowSimpleMessageBox")){fprintf(stderr,"%s\n",STR(A(2)));return 1;}
    if(strstr(name,"Window") || strstr(name,"Display") || strstr(name,"TextInput")) return display(m,symbol);
    if(strstr(name,"Audio") || strstr(name,"IO")) return w_streams(m,symbol);
    return w_sync(m,symbol);
}
