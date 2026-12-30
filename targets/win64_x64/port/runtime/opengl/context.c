/* All persistent state lives in the guest heap. Procedure tokens are indices,
   never host driver addresses. Unsupported extensions are absent. */
#include "w64.h"
#include "driver.h"
#define PROCS (PROC64+0x10000)
static int valid_dc(Device *d,u64 dc)
{
    return dc==1 || (dc>=2 && dc<=16 && d->windows[dc-1].hwnd);
}
typedef struct GL {
    u64 context,current,serial,version,vendor,extensions;
    u32 dc,error,color,owner;
    int interval;
    int viewport[4];
} GL;
static const char *const procs[]={
    "glClearColor","glClear","glReadPixels","glViewport","glGetError","glGetString",
    "glGetIntegerv","glFinish","glFlush","wglSwapIntervalEXT","wglGetSwapIntervalEXT",
    "wglGetExtensionsStringARB","wglCreateContextAttribsARB","wglChoosePixelFormatARB",
    "wglCreateContext","wglDeleteContext","wglMakeCurrent","wglGetCurrentDC",
    "wglGetCurrentContext","wglGetProcAddress","wglSwapBuffers","glScissor","glIsEnabled","wglShareLists",
    "wglGetPixelFormatAttribivARB","wglGetExtensionsStringEXT"
};
#define NPROC (sizeof procs/sizeof *procs)
static u64 lookup(Machine *m,const char *symbol)
{
#ifdef W64_GL
    u64 token=gl_token(m,symbol);
    if(token) return token;
#else
    (void)m;
#endif
    for(u32 i=0;i<NPROC;i++) if(!strcmp(symbol,procs[i])) return PROCS+i*8ull;
    return 0;
}
static u32 component(Machine *m,int j)
{
    float f;
    memcpy(&f,&m->cpu.ymm[j],4);
    return !(f>0)?0:f>=1?255:(u32)(f*255+0.5f);
}
static int resize(Machine *m,u32 width,u32 height)
{
    Device *d=&m->d;
    if(!width || !height || width>4096 || height>4096) return 0;
    if(d->framebuffer && width==d->width && height==d->height) return 1;
    if(m->gpu) return 0;
    u64 next=w_alloc(m,4ull*width*height);
    if(!next) return 0;
    w_free(m,d->framebuffer);
    d->framebuffer=next;d->width=width;d->height=height;return 1;
}
static u64 window(Machine *m,const char *name)
{
    Device *d=&m->d;
    u64 a=A(0),b=A(1),c=A(2);
#ifdef W64_JOYSTICKS
    if(!strncmp(name,"SDL_Joystick",12) || !strncmp(name,"SDL_Haptic",10) ||
       !strncmp(name,"SDL_GameController",18) || IS("SDL_IsGameController") || IS("SDL_NumJoysticks"))
        return w_joysticks(m,name);
#endif
    if(IS("SDL_CreateWindow")){
        if(!resize(m,U(3),U(4))) return 0;
        return d->window=0x57000001;
    }
    if(IS("SDL_SetWindowSize")) return resize(m,U(1),U(2))?0:BAD64;
    if(IS("SDL_GetWindowSize") || IS("SDL_GL_GetDrawableSize") || IS("SDL_Vulkan_GetDrawableSize")){
        if(b) PUT(b,4,d->width);
        if(c) PUT(c,4,d->height);
        return 0;
    }
    if(IS("SDL_GetDesktopDisplayMode") || IS("SDL_GetDisplayMode")){
        u64 out=IS("SDL_GetDisplayMode")?c:b;
        if(a || (IS("SDL_GetDisplayMode") && b)) return BAD64;
        memset(M(out,24),0,24);PUT(out,4,0x16161804);PUT(out+4,4,1280);
        PUT(out+8,4,720);PUT(out+12,4,60);return 0;
    }
    if(IS("SDL_GetWindowPixelFormat")) return 0x16161804;
    if(IS("SDL_GetVersion")){PUT(a,1,2);PUT(a+1,2,30);return 0;}
    if(IS("SDL_GetNumVideoDisplays") || IS("SDL_GetNumDisplayModes") || IS("SDL_SetHint")) return 1;
    if(IS("SDL_GetError")) return d->scratch+128;
    if(IS("SDL_GetDisplayDPI") || IS("SDL_GameControllerRumble") || IS("SDL_JoystickInstanceID")) return BAD64;
    if(IS("SDL_free")){w_free(m,a);return 0;}
    if(IS("SDL_Delay")){w_delay(m,U(0));return 0;}
    if(IS("SDL_PollEvent")){
        if(m->pump) m->pump(m);
        if(d->first==d->last) return 0;
        u32 e=d->queue[d->first%64],sc=e&65535;
        if(a){
            ++d->first;
            memset(M(a,56),0,56);PUT(a,4,e>>16?0x300:0x301);PUT(a+4,4,d->ms);
            PUT(a+8,4,1);PUT(a+12,1,e>>16);PUT(a+16,4,sc);
            PUT(a+20,4,sc==40?13:sc==41?27:sc>=4 && sc<30?sc+93:0x40000000|sc);
        }
        return 1;
    }
    return 0; /* No Vulkan surface, joystick, touch or sensors. */
}
static u64 readback(Machine *m,GL *g)
{
    Device *d=&m->d;
    u32 x=U(0),y=U(1),w=U(2),h=U(3),format=U(4);
    if(x>d->width || y>d->height || w>d->width-x || h>d->height-y ||
       (format!=0x1908 && format!=0x80e1) || U(5)!=0x1401){g->error=0x501;return 0;}
    u64 out=A(6);
    for(u32 j=0;j<h;j++) for(u32 i=0;i<w;i++){
        u32 v=(u32)GET(d->framebuffer+4ull*((d->height-1-y-j)*d->width+x+i),4);
        if(format==0x1908) v=(v&0xff00ff00)|((v&255)<<16)|((v>>16)&255);
        PUT(out+4ull*(j*w+i),4,v);
    }
    return 0;
}
/* The headless and live surfaces both request RGBA8, depth24, stencil8. */
static int format_attribute(u32 key)
{
    switch(key){
    case 0x2000:case 0x2001:case 0x2010:case 0x2011:case 0x20a9:return 1; /* sRGB capable */
    case 0x2003:return 0x2026; /* WGL_GENERIC_ACCELERATION_ARB */
    case 0x2013:return 0x202b; /* WGL_TYPE_RGBA_ARB */
    case 0x2014:return 32;
    case 0x2015:case 0x2017:case 0x2019:case 0x201b:case 0x2023:return 8;
    case 0x2016:return 16;
    case 0x2018:return 8;
    case 0x201c:case 0x2022:return 24;
    default:return 0;
    }
}
u64 w_opengl(Machine *m,const char *name)
{
    Device *d=&m->d;
    if(IS("@dispatch")){
#ifdef W64_GL
        if(m->cpu.rip>=PROC64+0x11000){
            GL *ctx=d->gl?(GL *)R(d->gl,sizeof(GL)):NULL;
            if(!ctx || !ctx->current || ctx->owner!=(u32)m->working+1) return 0;
            return gl_invoke(m,m->cpu.rip);
        }
#endif
        u64 index=(m->cpu.rip-PROCS)/8;
        if(index>=NPROC) return 0;
        name=procs[index];
    }
    /* Optional capture library is disabled in the offline desktop profile. */
    if(!strncmp(name,"ogr",3)) return 0;
    if(IS("lookup")) return lookup(m,STR(A(1)));
    if(!d->gl){
        d->gl=w_alloc(m,sizeof(GL));
        if(!d->gl) return 0;
    }
    GL *g=(GL *)M(d->gl,sizeof(GL));
    u64 a=A(0),b=A(1);
    u32 thread=(u32)m->working+1;
    int current=g->current && g->owner==thread;
    if(IS("ChoosePixelFormat")) return valid_dc(d,a);
    if(IS("DescribePixelFormat")){
        if(!valid_dc(d,a) || b!=1) return 0;
        if(A(3) && U(2)>=40){
            u64 q=A(3);
            if(!w_try_ptr(m,q,40,1)) return 0;
            memset(M(q,40),0,40);PUT(q,2,40);PUT(q+2,2,1);PUT(q+4,4,37);
            for(u32 j=0;j<9;j++) PUT(q+9+j,1,format_attribute(0x2014+j));
            PUT(q+23,1,24);PUT(q+24,1,8);
        }
        return 1;
    }
    if(IS("SetPixelFormat")){
        if(!valid_dc(d,a) || b!=1 || GET(W_PIXEL(a-1),4)) return 0;
        PUT(W_PIXEL(a-1),4,1);return 1;
    }
    if(IS("GetPixelFormat")) return valid_dc(d,a)?GET(W_PIXEL(a-1),4):0;
    if(IS("wglCreateContext") || IS("SDL_GL_CreateContext") || IS("wglCreateContextAttribsARB")){
        int sdl=IS("SDL_GL_CreateContext");
        if(g->context || (sdl?(!a || a!=d->window):(!valid_dc(d,a) || !GET(W_PIXEL(a-1),4)))) return 0;
        if(IS("wglCreateContextAttribsARB") && b) return 0;
        if(!d->framebuffer || (!sdl && d->windows[a-1].hwnd)){
            u32 width=1280,height=720;
            if(!sdl && d->windows[a-1].hwnd){
                GuestWindow *w=d->windows+a-1;
                s32 at[2];w_client(d,w->hwnd,at);
                u32 edge=(u32)at[0]-w->x,top=(u32)at[1]-w->y;
                if(w->width>2*edge && w->height>edge+top){
                    width=w->width-2*edge;height=w->height-edge-top;
                }
            }
            if(!resize(m,width,height)) return 0;
        }
#ifdef W64_GL
        if(!gl_open(m)) return 0;
#endif
        g->context=0x47000000+(++g->serial);
        g->viewport[2]=(int)d->width;g->viewport[3]=(int)d->height;
        if(sdl){g->current=g->context;g->owner=thread;g->dc=1;PUT(W_PIXEL(0),4,1);}
        return g->context;
    }
    if(IS("wglDeleteContext") || IS("SDL_GL_DeleteContext")){
        if(!a || a!=g->context || (g->current && !current)) return 0;
#ifdef W64_GL
        if(m->release) m->release(m);
#endif
        g->current=g->context=0;return 1;
    }
    /* One virtual context. There is no second namespace to merge. */
    if(IS("wglShareLists")){PUT(d->scratch+48,4,6);return 0;}
    if(IS("wglMakeCurrent")){
        if(g->current && !current) return 0;
        if(!b){g->current=0;g->dc=0;return 1;}
        if(!valid_dc(d,a) || !GET(W_PIXEL(a-1),4) || b!=g->context) return 0;
        g->dc=(u32)a;
        g->current=b;g->owner=thread;return 1;
    }
    if(IS("wglGetCurrentContext")) return current?g->current:0;
    if(IS("wglGetCurrentDC")) return current?g->dc:0;
    if(IS("wglGetProcAddress") || IS("SDL_GL_GetProcAddress")) return current && a?lookup(m,STR(a)):0;
    if(!strncmp(name,"SDL_",4) && !IS("SDL_GL_SwapWindow")) return window(m,name);
    /* These name their device context, so no current context is needed. */
    if(!current && !IS("wglChoosePixelFormatARB") && !IS("wglGetPixelFormatAttribivARB") &&
       !IS("wglGetExtensionsStringARB")) return 0;
    if(IS("wglSwapBuffers") || IS("SwapBuffers") || IS("SDL_GL_SwapWindow")){
        if(a!=(IS("SDL_GL_SwapWindow")?d->window:g->dc)) return 0;
#ifdef W64_GL
        if(!gl_present(m)) return 0;
#endif
        w_refresh(d);
        if(m->gl_texture) m->post_gpu(m,m->gl_texture);
        else if(m->present) m->present(m);
        m->posted=1;return 1;
    }
    if(IS("wglChoosePixelFormatARB")){
        if(!valid_dc(d,a) || !w_try_ptr(m,A(5),4,1)) return 0;
        if(U(3) && !w_try_ptr(m,A(4),4,1)) return 0;
        /* The one format has no sample buffers. Say so when a guest asks for some. */
        int samples=0;
        for(u32 j=0;b && j<64 && w_try_ptr(m,b+8*j,8,0) && GET(b+8*j,4);j++)
            samples|=(GET(b+8*j,4)==0x2041 || GET(b+8*j,4)==0x2042) && GET(b+8*j+4,4);
        if(U(3) && !samples) PUT(A(4),4,1);
        PUT(A(5),4,!samples);return 1;
    }
    if(IS("wglGetPixelFormatAttribivARB")){
        u64 n=U(3),keys=A(4),values=A(5);
        if(!valid_dc(d,a) || b!=1 || U(2) || n>256 ||
           !w_try_ptr(m,keys,4*n,0) || !w_try_ptr(m,values,4*n,1)) return 0;
        for(u32 j=0;j<n;j++) PUT(values+4*j,4,format_attribute((u32)GET(keys+4*j,4)));
        return 1;
    }
    if(IS("wglSwapIntervalEXT")){
        if((s32)a<0) return 0;
        g->interval=(int)a;return 1;
    }
    if(IS("wglGetSwapIntervalEXT")) return (u32)g->interval;
    if(IS("wglGetExtensionsStringARB") || IS("wglGetExtensionsStringEXT")){
        if(IS("wglGetExtensionsStringARB") && !valid_dc(d,a)) return 0;
        static const char ext[]="WGL_EXT_swap_control WGL_ARB_pixel_format WGL_ARB_extensions_string "
            "WGL_EXT_extensions_string WGL_ARB_multisample WGL_ARB_framebuffer_sRGB WGL_EXT_framebuffer_sRGB";
        if(!g->extensions) g->extensions=w_copy(m,ext,sizeof ext);
        return g->extensions;
    }
#ifdef W64_GL
    u64 token=gl_token(m,name);
    if(token) return gl_invoke(m,token);
#endif
    if(IS("glViewport")) for(u32 i=0;i<4;i++) g->viewport[i]=(int)A(i);
    if(IS("glGetIntegerv") && a==0xba2) memcpy(M(b,16),g->viewport,16);
    if(IS("glGetError")){u32 error=g->error;g->error=0;return error;}
    if(IS("glGetString")){
        if(a==0x1f03) return d->scratch+128;
        if(!g->version) g->version=w_copy(m,"1.1 W64",8);
        if(!g->vendor) g->vendor=w_copy(m,"W64",4);
        return a==0x1f02?g->version:g->vendor;
    }
    if(IS("glClearColor")) g->color=component(m,0)<<16|component(m,1)<<8|component(m,2)|component(m,3)<<24;
    if(IS("glClear") && (a&0x4000)){
        u32 *pixels=(u32 *)M(d->framebuffer,4ull*d->width*d->height);
        for(u32 j=0;j<d->width*d->height;j++) pixels[j]=g->color;
    }
    if(IS("glReadPixels")) return readback(m,g);
    return 0;
}
