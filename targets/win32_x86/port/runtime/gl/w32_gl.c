/* Virtual WGL contexts and DCs, separate from host drawable handles. */
#include "context.h"
#pragma comment(lib,"opengl32.lib")

typedef struct {
    u32 serial;
    Surface surfaces[32];
    GLContext contexts[32];
} Driver;
static Driver *live;
static HGLRC bound;

void gl_unbind(void)
{
    if (bound) wglMakeCurrent(NULL,NULL);
    bound=NULL;
}

static void close_driver(void)
{
    gl_unbind();
    if (!live) return;
    for (u32 i=0;i<32;++i) {
        GLContext *g=live->contexts+i;
        if (g->rc) wglDeleteContext(g->rc);
    }
    for (u32 i=0;i<32;++i) gl_release(live->surfaces+i);
    free(live);
    live=NULL;
}

/* History takes a boot snapshot before any GL call. A nonempty snapshot
 * parks the whole live driver while historical replay runs in fresh contexts.
 * No host handles are serialized into the guest or session file. */
static void state(Snapshot *s)
{
    if (s->load) close_driver();
    SAVE(live);
    if (!s->load && live) { gl_unbind(); live=NULL; }
}
const WPack w_pack_gl={.state=state,.close=close_driver};

static Surface *surface(u32 id,int create)
{
    if (!id || !w_screen_dc(id)) return NULL;
    if (!live && create) live=calloc(1,sizeof *live);
    if (!live) return NULL;
    Surface *empty=NULL;
    for (u32 i=0;i<32;++i) {
        Surface *s=live->surfaces+i;
        if (s->id==id) return s;
        if (!s->id) empty=s;
    }
    if (!create || !empty) return NULL;
    empty->id=id;
    return empty;
}

static GLContext *context(u32 handle)
{
    if (live) for (u32 i=0;i<32;++i)
        if (live->contexts[i].handle==handle) return live->contexts+i;
    return NULL;
}

static GLContext *owned(void)
{
    if (live) for (u32 i=0;i<32;++i) {
        GLContext *g=live->contexts+i;
        if (g->handle && g->owner==w_thread->tid) return g;
    }
    return NULL;
}

GLContext *gl_current(void)
{
    GLContext *g=owned();
    if (!g || g->rc==bound) return g;
    Surface *s=surface(g->dc,0);
    if (!s || !wglMakeCurrent(s->dc,g->rc)) { bound=NULL; return NULL; }
    bound=g->rc;
    return g;
}

static u32 make_current(u32 dc,u32 rc)
{
    GLContext *old=owned(),*g=rc ? context(rc) : NULL;
    if (rc) {
        if (!g || (g->owner && g!=old)) return w_error(ERROR_BUSY);
        Surface *s=surface(dc,0);
        if (!gl_drawable(s) || !wglMakeCurrent(s->dc,g->rc)) { bound=NULL; return w_error(6); }
        bound=g->rc;
    } else gl_unbind();
    if (old) old->owner=old->dc=0;
    if (g) { g->dc=dc; g->owner=w_thread->tid; }
    return 1;
}

static u32 swap(u32 dc,int gdi)
{
    GLContext *g=gl_current();
    Surface *s=surface(dc,0);
    if (!g || g->dc!=dc || !s || g->primitive) return w_error(6);
    if (g->interval) {
        u32 delay=(g->interval*1000+30)/60;
        if (w_ms-g->last<delay) w_advance(delay-(w_ms-g->last));
        if (gl_current()!=g) return w_error(6);
    }
    g->last=w_ms;
    if (!gl_present(s)) return w_error(8);
    /* The common ABI parks GDI after retiring its stdcall words. WGL
     * parks here, resuming the same fiber to finish the return. */
    if (!gdi) {
        if (w_first && w_nonblank) w_finish(0);
        w_park();
    }
    return 1;
}

static int valid(u32 p) { return p && rd16(p)==40 && rd16(p+2)==1; }

u32 w_gl_format(WApi api,const u32 *a)
{
    u32 dc=a[0];
    if (!w_screen_dc(dc)) return w_error(6);
    switch (api) {
    case A_SwapBuffers: return swap(dc,1);
    case A_ChoosePixelFormat: api=A_wglChoosePixelFormat; break;
    case A_DescribePixelFormat: api=A_wglDescribePixelFormat; break;
    case A_SetPixelFormat: api=A_wglSetPixelFormat; break;
    case A_GetPixelFormat: api=A_wglGetPixelFormat; break;
    default: break;
    }
    switch (api) {
    case A_wglChoosePixelFormat: return valid(a[1]) ? 1 : w_error(87);
    case A_wglGetPixelFormat: return surface(dc,0)!=NULL;
    case A_wglSetPixelFormat:
        if (a[1]!=1 || surface(dc,0) || (a[2] && !valid(a[2]))) return w_error(2000);
        return surface(dc,1) ? 1 : w_error(8);
    case A_wglDescribePixelFormat:
        if (a[1]!=1) return w_error(2000);
        if (a[3]) {
            if (a[2]<40) return w_error(122);
            PIXELFORMATDESCRIPTOR pfd={.nSize=40,.nVersion=1,
                .dwFlags=PFD_DRAW_TO_WINDOW|PFD_DOUBLEBUFFER|PFD_SUPPORT_OPENGL,
                .cColorBits=32,.cRedBits=8,.cRedShift=16,.cGreenBits=8,.cGreenShift=8,
                .cBlueBits=8,.cDepthBits=24,.cStencilBits=8};
            memcpy(w_ptr(a[3],40,1),&pfd,40);
        }
        return 1;
    default: return swap(dc,0);
    }
}

u32 w_wgl(WApi api,const u32 *a)
{
    GLContext *g=gl_current(),*x=NULL,*y=NULL;
    switch (api) {
    case A_wglCreateLayerContext: if (a[1]) return w_error(2000);
        /* fall through */
    case A_wglCreateContext: {
        Surface *s=surface(a[0],0);
        if (!gl_drawable(s)) return w_error(2000);
        x=context(0);
        if (!x) return w_error(2000);
        HGLRC rc=wglCreateContext(s->dc);
        if (!rc) return w_error(GetLastError());
        x->rc=rc;
        x->draw=x->read=GL_BACK;
        return x->handle=0x47000000u+(++live->serial);
    }
    case A_wglDeleteContext:
        x=context(a[0]);
        if (!a[0] || !x || (x->owner && x!=g)) return w_error(6);
        if (bound==x->rc) gl_unbind();
        if (!wglDeleteContext(x->rc)) return w_error(GetLastError());
        *x=(GLContext){0};
        return 1;
    case A_wglMakeCurrent: return make_current(a[0],a[1]);
    case A_wglGetCurrentContext: return g ? g->handle : 0;
    case A_wglGetCurrentDC: return g ? g->dc : 0;
    case A_wglShareLists: case A_wglCopyContext:
        x=context(a[0]); y=context(a[1]);
        if (!a[0] || !a[1] || !x || !y) return w_error(6);
        return api==A_wglShareLists ? wglShareLists(x->rc,y->rc) : wglCopyContext(x->rc,y->rc,a[2]);
    case A_wglGetProcAddress: {
        if (!g || !a[0]) return 0;
        const char *name=w_str(a[0]);
        u32 token=w_export(w_module("opengl32"),name);
        if (token && (token&0xfffffff)>=A_glDrawRangeElements && !gl_extension(name)) return 0;
        return token;
    }
    case A_wglSwapLayerBuffers: return a[1]==WGL_SWAP_MAIN_PLANE ? swap(a[0],0) : w_error(2000);
    case A_wglSwapIntervalEXT:
        if (!g || a[0]>60) return 0;
        g->interval=a[0]; return 1;
    case A_wglGetSwapIntervalEXT: return g ? g->interval : 0;
    case A_wglGetExtensionsStringARB: case A_wglGetExtensionsStringEXT:
        if (!g) return 0;
        if (!g->strings[4]) g->strings[4]=w_string("WGL_EXT_swap_control");
        return g->strings[4];
    case A_wglUseFontBitmapsA: case A_wglUseFontOutlinesA: {
        Surface *s=surface(a[0],0);
        if (!g || !s || !s->dc || a[2]>65536) return w_error(6);
        if (api==A_wglUseFontBitmapsA) return wglUseFontBitmapsA(s->dc,a[1],a[2],a[3]);
        return wglUseFontOutlinesA(s->dc,a[1],a[2],a[3],real32(a[4]),real32(a[5]),(int)a[6],
            a[7] ? (GLYPHMETRICSFLOAT *)w_ptr(a[7],a[2]*sizeof(GLYPHMETRICSFLOAT),1) : NULL);
    }
    default: return w_error(2000); /* No overlay planes or indexed palettes on the RGBA drawable. */
    }
}
