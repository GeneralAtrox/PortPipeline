/* Base owns the only window. Recording runs can use an ICD pbuffer.
 * Idle/headless runs draw directly into a CPU DIB without GPU readback. */
#include "context.h"
#include "host.h"
#include "session_priv.h"
#include "w32_windows.h"

static int proc(const char *name,void *fn)
{
    PROC p=gl_extension(name);
    if (!p) return 0;
    memcpy(fn,&p,sizeof p);
    return 1;
}

static void destroy(Surface *s)
{
    if (s->pbuffer) {
        if (s->reader) wglDeleteContext(s->reader);
        if (s->dc) s->drop_dc(s->pbuffer,s->dc);
        s->drop(s->pbuffer);
        free(s->pixels);
    } else if (s->dc) {
        if (s->old) SelectObject(s->dc,s->old);
        if (s->bitmap) DeleteObject(s->bitmap);
        DeleteDC(s->dc);
    }
}

void gl_release(Surface *s)
{
    destroy(s);
    *s=(Surface){0};
}

static int create_pbuffer(Surface *s,HDC parent)
{
    BOOL (WINAPI *choose)(HDC,const int *,const float *,UINT,int *,UINT *);
    HANDLE (WINAPI *create)(HDC,int,int,int,const int *);
    HDC (WINAPI *get_dc)(HANDLE);
    if (!proc("wglChoosePixelFormatARB",&choose) || !proc("wglCreatePbufferARB",&create) ||
        !proc("wglGetPbufferDCARB",&get_dc) || !proc("wglReleasePbufferDCARB",&s->drop_dc) ||
        !proc("wglDestroyPbufferARB",&s->drop)) return 0;
    /* Single buffered RGBA, at least 24 depth and 8 stencil bits. */
    const int attrs[]={0x202d,1,0x2010,1,0x2011,0,0x2013,0x202b,0x2014,32,0x2022,24,0x2023,8,0};
    int format=0;
    UINT n=0;
    if (!choose(parent,attrs,NULL,1,&format,&n) || !n) return 0;
    s->pbuffer=create(parent,format,(int)s->w,(int)s->h,NULL);
    if (!s->pbuffer) return 0;
    s->dc=get_dc(s->pbuffer);
    s->pixels=malloc((size_t)s->w*s->h*4);
    if (s->dc && s->pixels) s->reader=wglCreateContext(s->dc);
    if (s->reader) return 1;
    destroy(s);
    s->pbuffer=NULL; s->dc=NULL; s->pixels=NULL;
    return 0;
}

static int accelerated(Surface *s)
{
    /* Ordinary play already draws into resident DIB memory. Keep that
     * path for wall-clock recording too. Old recordings retain their ICD
     * choice. A PBO queue would delay the pixels relative to the F6 point. */
    if (w_headless || session_marked("w32dib1")) return 0;
    if (!host_fixed_clock() && !w_trace && !host_arg("--capture-bmp")) return 0;
    if (!(session_recording() || session_replaying() || host_arg("--capture-bmp"))) return 0;
    HWND window=(HWND)host_window_hwnd();
    if (!window) return 0;
    HDC parent=GetDC(window);
    if (!parent) return 0;
    PIXELFORMATDESCRIPTOR pfd={.nSize=sizeof pfd,.nVersion=1,
        .dwFlags=PFD_DRAW_TO_WINDOW|PFD_DOUBLEBUFFER|PFD_SUPPORT_OPENGL,
        .cColorBits=32,.cDepthBits=24,.cStencilBits=8};
    int fmt=GetPixelFormat(parent);
    if (!fmt) {
        fmt=ChoosePixelFormat(parent,&pfd);
        if (fmt && !SetPixelFormat(parent,fmt,&pfd)) fmt=0;
    }
    HGLRC rc=fmt ? wglCreateContext(parent) : NULL;
    int ok=rc && wglMakeCurrent(parent,rc) && create_pbuffer(s,parent);
    wglMakeCurrent(NULL,NULL);
    if (rc) wglDeleteContext(rc);
    ReleaseDC(window,parent);
    return ok;
}

static int bitmap(Surface *s)
{
    BITMAPINFO info={0};
    info.bmiHeader.biSize=sizeof info.bmiHeader;
    info.bmiHeader.biWidth=(LONG)s->w;
    info.bmiHeader.biHeight=(LONG)s->h;
    info.bmiHeader.biPlanes=1;
    info.bmiHeader.biBitCount=32;
    s->dc=CreateCompatibleDC(NULL);
    if (!s->dc) return 0;
    void *bits=NULL;
    s->bitmap=CreateDIBSection(s->dc,&info,DIB_RGB_COLORS,&bits,NULL,0);
    s->pixels=bits;
    s->old=s->bitmap ? SelectObject(s->dc,s->bitmap) : NULL;
    PIXELFORMATDESCRIPTOR pfd={.nSize=sizeof pfd,.nVersion=1,
        .dwFlags=PFD_DRAW_TO_BITMAP|PFD_SUPPORT_OPENGL|PFD_SUPPORT_GDI,
        .cColorBits=32,.cDepthBits=24,.cStencilBits=8};
    int fmt=s->old ? ChoosePixelFormat(s->dc,&pfd) : 0;
    return fmt && SetPixelFormat(s->dc,fmt,&pfd);
}

int gl_drawable(Surface *s)
{
    if (!s) return 0;
    Surface next={.id=s->id,.w=w_width,.h=w_height};
    if (s->id!=0x60000000) {
        Window *w=w_lookup_window(s->id-0x60000000);
        if (!w) return 0;
        u32 x=w->style&0x40000 ? 4 : w->style&0xc00000 ? 1 : 0;
        u32 y=x+((w->style&0xc00000)==0xc00000 ? 19u : 0u);
        next.w=w->rect[2]-w->rect[0]-2*x;
        next.h=w->rect[3]-w->rect[1]-x-y;
    }
    if (!next.w || !next.h || next.w>8192 || next.h>8192) return 0;
    if (s->dc && s->w==next.w && s->h==next.h) return 1;
    gl_unbind();
    if (!accelerated(&next) && !bitmap(&next)) { destroy(&next); return 0; }
    if (s->dc && !!s->pbuffer!=!!next.pbuffer) { destroy(&next); return 0; }
    destroy(s);
    *s=next;
    return 1;
}

int gl_present(Surface *s)
{
    if (s->pbuffer) {
        /* A separate context cannot inherit guest packing, transfers or
         * a full attribute stack. No host state touches guest GL queries. */
        HGLRC guest=wglGetCurrentContext();
        glFinish();
        if (!wglMakeCurrent(s->dc,s->reader)) { gl_unbind(); return 0; }
        glReadPixels(0,0,(GLsizei)s->w,(GLsizei)s->h,GL_BGRA_EXT,GL_UNSIGNED_BYTE,s->pixels);
        if (!wglMakeCurrent(s->dc,guest)) { gl_unbind(); return 0; }
    } else {
        /* GL 1.1 must finish writing the bitmap before CPU access. There
         * is no GPU transfer. Base posts live frames on its show thread. */
        glFinish();
    }
    w_present_bottom_up(s->id,s->w,s->h,s->pixels);
    return 1;
}
