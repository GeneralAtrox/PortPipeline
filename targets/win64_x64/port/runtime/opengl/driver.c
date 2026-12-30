/* The kit owns its window and presentation. Render into a pbuffer or headless DIB. */
#include "w64.h"
#ifdef W64_GL
#include <windows.h>
#include <GL/gl.h>
#include "driver.h"
#include "live.h"
#define FIRST (PROC64+0x11000)
static const char *const names[]={
#include "gl_names.inc"
};
#define COUNT (sizeof names/sizeof *names)
typedef struct Mapping {
    GLuint id;
    u32 flags;
    u64 guest,size;
    u8 *host;
} Mapping;
#include "submission.h"
typedef struct Driver {
    Submission state;
    int buffers,volumes;
    Live live;
    HDC dc;
    HGLRC rc;
    HWND window;
    HBITMAP bitmap;
    HGDIOBJ prior;
    HDC parent;
    HANDLE surface;
    int (WINAPI *drop_dc)(HANDLE,HDC);
    BOOL (WINAPI *drop_surface)(HANDLE);
    PROC f[COUNT];
    Mapping maps[64];
    void *fences[256];
    u64 active,fixed;
    u8 dirty[DIRTY64];
    u32 w,h;
} Driver;

typedef struct ClientArray {
    u64 addr;
    u32 size,type,stride,enabled,vbo;
} ClientArray;

#include "fixed_state.h"
static void release(Machine *m)
{
    Driver *g=m->gpu;
    if(!g) return;
    live_close(&g->live);m->gl_texture=NULL;m->capture_gpu=NULL;
    if(g->rc){wglMakeCurrent(NULL,NULL);wglDeleteContext(g->rc);}
    if(g->surface){
        if(g->dc) g->drop_dc(g->surface,g->dc);
        g->drop_surface(g->surface);
    }
    if(g->parent) ReleaseDC(g->window,g->parent);
    if(!g->window && g->dc){
        if(g->prior) SelectObject(g->dc,g->prior);
        if(g->bitmap) DeleteObject(g->bitmap);
        DeleteDC(g->dc);
    }
    for(unsigned i=0;i<64;i++) w_free(m,g->maps[i].guest);
    w_free(m,g->fixed);w_free(m,g->active);
    m->restore_gpu=NULL;m->dirty_pages=NULL;free(g);m->gpu=NULL;
}
static int dib(Driver *g)
{
    g->dc=CreateCompatibleDC(NULL);
    if(!g->dc) return 0;
    BITMAPINFO info={0};
    info.bmiHeader.biSize=sizeof info.bmiHeader;
    info.bmiHeader.biWidth=(LONG)g->w;info.bmiHeader.biHeight=(LONG)g->h;
    info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
    void *pixels=NULL;
    g->bitmap=CreateDIBSection(g->dc,&info,DIB_RGB_COLORS,&pixels,NULL,0);
    if(!g->bitmap) return 0;
    g->prior=SelectObject(g->dc,g->bitmap);
    return g->prior!=NULL;
}

static int extension(const char *name,void *fn)
{
    PROC proc=wglGetProcAddress(name);
    if((uintptr_t)proc<=3 || (uintptr_t)proc==UINTPTR_MAX) return 0;
    memcpy(fn,&proc,sizeof proc);return 1;
}

static int offscreen(Driver *g)
{
    BOOL (WINAPI *choose)(HDC,const int *,const float *,UINT,int *,UINT *);
    HANDLE (WINAPI *create)(HDC,int,int,int,const int *);
    HDC (WINAPI *get_dc)(HANDLE);
    if(!extension("wglChoosePixelFormatARB",&choose) ||
       !extension("wglCreatePbufferARB",&create) ||
       !extension("wglGetPbufferDCARB",&get_dc) ||
       !extension("wglReleasePbufferDCARB",&g->drop_dc) ||
       !extension("wglDestroyPbufferARB",&g->drop_surface)) return 0;
    /* 0x20a9 asks for sRGB writes, which stay off until the guest enables them. */
    int attrs[]={0x202d,1,0x2010,1,0x2013,0x202b,0x2014,32,0x2022,24,0x2023,8,0x20a9,1,0},format=0;
    UINT count=0;
    if(!choose(g->parent,attrs,NULL,1,&format,&count) || !count){
        attrs[12]=0;
        if(!choose(g->parent,attrs,NULL,1,&format,&count) || !count) return 0;
    }
    g->surface=create(g->parent,format,(int)g->w,(int)g->h,NULL);
    if(!g->surface) return 0;
    g->dc=get_dc(g->surface);
    if(!g->dc) return 0;
    wglMakeCurrent(NULL,NULL);wglDeleteContext(g->rc);
    g->rc=wglCreateContext(g->dc);
    return g->rc && wglMakeCurrent(g->dc,g->rc);
}

static int restore_fences(Machine *m);
int gl_open(Machine *m)
{
    if(m->gpu) return 0;
    Driver *g=calloc(1,sizeof *g);
    if(!g) return 0;
    m->gpu=g;m->release=release;
    g->active=w_alloc(m,256+4*sizeof(ClientArray));
    if(!g->active) goto fail;
    m->restore_gpu=restore_fences;
    for(u32 j=0;j<m->p->count;j++) if(!strcmp(m->p->imports[j].name,"glVertexPointer")){
        g->fixed=w_alloc(m,sizeof(FixedState));
        if(!g->fixed) goto fail;
        m->capture_gpu=capture_fixed;break;
    }
    g->w=m->d.width;g->h=m->d.height;
    g->window=(HWND)m->host_hwnd;
    if(g->window){
        g->dc=g->parent=GetDC(g->window);
        if(!g->dc) goto fail;
    }else if(!dib(g)) goto fail;
    PIXELFORMATDESCRIPTOR fmt={0};
    fmt.nSize=sizeof fmt;fmt.nVersion=1;fmt.dwFlags=PFD_SUPPORT_OPENGL|
        (g->window?(PFD_DRAW_TO_WINDOW|PFD_DOUBLEBUFFER):(PFD_DRAW_TO_BITMAP|PFD_SUPPORT_GDI));
    fmt.cColorBits=32;fmt.cDepthBits=24;fmt.cStencilBits=8;
    if(!GetPixelFormat(g->dc)){
        int index=ChoosePixelFormat(g->dc,&fmt);
        if(!index || !SetPixelFormat(g->dc,index,&fmt)) goto fail;
    }
    g->rc=wglCreateContext(g->dc);
    if(!g->rc || !wglMakeCurrent(g->dc,g->rc)) goto fail;
    if(g->window && !offscreen(g)) goto fail;
    HMODULE library=GetModuleHandleW(L"opengl32.dll");
    for(u32 i=0;i<COUNT;i++){
        PROC addr=wglGetProcAddress(names[i]);
        if((uintptr_t)addr<=3 || (uintptr_t)addr==UINTPTR_MAX) addr=GetProcAddress(library,names[i]);
        g->f[i]=addr;
        if(!strcmp(names[i],"glBindBuffer")) g->buffers=addr!=NULL;
        if(!strcmp(names[i],"glTexImage3D")) g->volumes=addr!=NULL;
    }
    return 1;
fail:
    release(m);return 0;
}

u64 gl_token(Machine *m,const char *name)
{
    Driver *g=m->gpu;
    if(g && m->release==release) for(u32 i=0;i<COUNT;i++) if(g->f[i] && IS(names[i])) return FIRST+i*8ull;
    return 0;
}

static float scalar(Machine *m,u32 j)
{
    float v;
    u32 bits=j<4?m->cpu.ymm[j].d[0]:U(j);
    memcpy(&v,&bits,4);return v;
}
static int buffer_bound(int draw)
{
    GLint binding=0;
    glGetIntegerv(draw?0x8895:0x8894,&binding);
    return binding!=0;
}
static void *offset(Machine *m,u32 j,int draw)
{
    return buffer_bound(draw)?(void *)(uintptr_t)A(j):NULL;
}
static void *pointer(Machine *m,u32 j,u64 size,int write)
{
    u64 addr=A(j);
    if(!addr) return NULL;
    if(size>CAP64) abort();
    return w_ptr(m,addr,size,write);
}
static u64 query_size(u32 key)
{
    if(key==0x86a3 || key==0x8df8 || key==0x87ff) return 4096;
    return 64;
}
static int pixel_state(void)
{
    GLint v=0;
    static const GLenum settings[]={GL_PACK_ROW_LENGTH,GL_PACK_SKIP_ROWS,GL_PACK_SKIP_PIXELS,
        GL_UNPACK_ROW_LENGTH,GL_UNPACK_SKIP_ROWS,GL_UNPACK_SKIP_PIXELS,0x88ed,0x88ef};
    for(u32 i=0;i<sizeof settings/sizeof *settings;i++){
        glGetIntegerv(settings[i],&v);
        if(v) return 0;
    }
    return 1;
}
/* Layers follow each other without a gap unless an image height is set. */
static int volume_state(void)
{
    GLint skip=0,height=0;
    glGetIntegerv(0x806d,&skip);glGetIntegerv(0x806e,&height);
    return !skip && !height;
}
static u64 span(u32 w,u32 h,u32 format,u32 type,int pack)
{
    if(!w || !h) return 0;
    if(w>16384) return BAD64;
    u32 n=format==GL_RED || format==GL_ALPHA || format==GL_DEPTH_COMPONENT || format==GL_LUMINANCE?1:
          format==0x8227 || format==GL_LUMINANCE_ALPHA?2:format==GL_RGB || format==0x80e0?3:4;
    u32 bytes=type==GL_UNSIGNED_BYTE || type==GL_BYTE?1:type==GL_SHORT || type==GL_UNSIGNED_SHORT ||
              type==0x140b?2:type==GL_DOUBLE?8:4;
    GLint align=4;
    glGetIntegerv(pack?GL_PACK_ALIGNMENT:GL_UNPACK_ALIGNMENT,&align);
    u64 row=(u64)w*n*bytes;
    return row+((row+(u32)align-1)&~((u64)align-1))*(h-1);
}
static u64 pixels(Machine *m,u32 size,u32 fmt)
{
    return U(size+1)>16384?BAD64:span(U(size),U(size+1),U(fmt),U(fmt+1),fmt==4);
}
static u64 volume(Machine *m,u32 size,u32 fmt)
{
    if(U(size+1)>16384 || U(size+2)>16384) return BAD64;
    return span(U(size),U(size+1)*U(size+2),U(fmt),U(fmt+1),0);
}
static u64 shader(Machine *m,PROC proc)
{
    typedef void (APIENTRY *F)(GLuint,GLsizei,const char *const *,const GLint *);
    F fn;memcpy(&fn,&proc,sizeof fn);
    const char *parts[256];
    u32 n=U(1);
    if(n>256) return 0;
    const GLint *lens=A(3)?(const GLint *)R(A(3),4ull*n):NULL;
    for(u32 j=0;j<n;j++){
        u64 a=GET(A(2)+8ull*j,8);
        parts[j]=lens && lens[j]>=0?(const char *)R(a,lens[j]):STR(a);
    }
    fn(U(0),(int)n,parts,lens);return 0;
}
/* Never expose a driver pointer. Map a guest shadow and copy coherent
   writes to the live GL mapping before draw commands. */
static GLuint bound_id(GLenum target)
{
    GLint id=0;
    switch(target){
    case 0x8892:glGetIntegerv(0x8894,&id);break;
    case 0x8893:glGetIntegerv(0x8895,&id);break;
    case 0x8c2a:case 0x8a11:case 0x90d2:glGetIntegerv(target,&id);break;
    case 0x88eb:glGetIntegerv(0x88ed,&id);break;
    case 0x88ec:glGetIntegerv(0x88ef,&id);break;
    }
    return (GLuint)id;
}
static void forget(Machine *m,Mapping *map)
{
    w_free(m,map->guest);memset(map,0,sizeof *map);
}
static void upload(Machine *m,Mapping *map,u64 start,u64 size)
{
    if((map->flags&2) && start<=map->size && size<=map->size-start)
        memcpy(map->host+start,R(map->guest+start,size),size);
}
static void coherent(Machine *m,Driver *g)
{
    if(!m->dirty_pages) return;
    for(unsigned j=0;j<64;j++){
        Mapping *map=g->maps+j;
        if(!(map->flags&128)) continue;
        for(u64 pos=0;pos<map->size;){
            u64 addr=map->guest+pos-ARENA64;
            u64 n=4096-(addr&4095);
            if(n>map->size-pos) n=map->size-pos;
            if(g->dirty[addr>>12] || (pos && g->dirty[(addr>>12)-1])) upload(m,map,pos,n);
            pos+=n;
        }
    }
    /* Adjacent mappings can share a dirty page. */
    for(unsigned j=0;j<64;j++){
        Mapping *map=g->maps+j;
        if(map->flags&128) memset(g->dirty+((map->guest-ARENA64)>>12),0,
                                  ((map->guest&4095)+map->size+4095)>>12);
    }
}
static u64 mapped_buffer(Machine *m,Driver *g,const char *name,PROC proc)
{
    GLuint id=bound_id(U(0));
    if(!id) return 0;
    Mapping *empty=NULL,*map=NULL;
    for(unsigned j=0;j<64;j++){
        if(g->maps[j].id==id) map=g->maps+j;
        if(!g->maps[j].id) empty=g->maps+j;
    }
    if(IS("glBufferData")){
        if(map) forget(m,map);
        return 0;
    }
    if(IS("glMapBufferRange")){
        typedef void *(APIENTRY *F)(GLenum,s64,s64,u32);
        F fn;memcpy(&fn,&proc,sizeof fn);
        u64 n=A(2);
        if(!empty || map || !n || n>CAP64) return 0;
        u64 guest=w_alloc(m,n);
        if(!guest) return 0;
        u8 *host=fn(U(0),(s64)A(1),(s64)n,U(3));
        if(!host){w_free(m,guest);return 0;}
        if(U(3)&1) memcpy(M(guest,n),host,n);
        *empty=(Mapping){id,U(3),guest,n,host};
        if(U(3)&128) m->dirty_pages=g->dirty;
        return guest;
    }
    if(!map) return 0;
    if(IS("glFlushMappedBufferRange")){
        typedef void (APIENTRY *F)(GLenum,s64,s64);
        F fn;memcpy(&fn,&proc,sizeof fn);
        upload(m,map,A(1),A(2));fn(U(0),(s64)A(1),(s64)A(2));return 0;
    }
    typedef GLboolean (APIENTRY *F)(GLenum);
    F fn;memcpy(&fn,&proc,sizeof fn);
    if(!(map->flags&16)) upload(m,map,0,map->size);
    forget(m,map);return fn(U(0));
}
static void delete_mappings(Machine *m,Driver *g)
{
    if(!U(0) || !A(1)) return;
    const GLuint *ids=(const GLuint *)R(A(1),4ull*U(0));
    for(unsigned j=0;j<64;j++) if(g->maps[j].id)
        for(u32 k=0;k<U(0);k++) if(g->maps[j].id==ids[k]){forget(m,g->maps+j);break;}
}
#include "fences.h"

#include "client_arrays.h"

u64 gl_invoke(Machine *m,u64 token)
{
    Driver *g=m->gpu;
    u64 i=(token-FIRST)/8;
    if(!g || i>=COUNT || !g->f[i]) return 0;
    const char *name=names[i];
    PROC proc=g->f[i];
    switch(i){
#include "gl_calls.inc"
    }
    if(strstr(name,"Sync")) return fence_command(m,g,name,proc);
    if(IS("glMapBufferRange") || IS("glUnmapBuffer") || IS("glFlushMappedBufferRange"))
        return mapped_buffer(m,g,name,proc);
    if(IS("glShaderSource")) return shader(m,proc);
    if(IS("glGetString") || IS("glGetStringi")){
        typedef const GLubyte *(APIENTRY *F)(GLenum,GLuint);
        F fn;memcpy(&fn,&proc,sizeof fn);
        const char *v=(const char *)(IS("glGetString")?glGetString(U(0)):fn(U(0),U(1)));
        return v?w_copy(m,v,strlen(v)+1):0;
    }
    return 0;
}
static int gl_exact(Machine *m)
{
    Driver *g=m->gpu;
    if(!g || !pixel_state()) return 0;
    u32 w=m->d.width,h=m->d.height;
    if(w!=g->w || h!=g->h) return 0;
    if(g->fixed) capture_fixed(m);
    GLint align=4;
    glGetIntegerv(GL_PACK_ALIGNMENT,&align);
    glPixelStorei(GL_PACK_ALIGNMENT,4);
    u32 *buf=(u32 *)M(m->d.framebuffer,4ull*w*h);
    glReadPixels(0,0,(GLsizei)w,(GLsizei)h,GL_RGBA,GL_UNSIGNED_BYTE,buf);
    glPixelStorei(GL_PACK_ALIGNMENT,align);
    for(u32 y=0;y<(h+1)/2;y++) for(u32 x=0;x<w;x++){
        u32 i=y*w+x,j=(h-1-y)*w+x,a=buf[i],b=buf[j];
        buf[i]=(b&0xff00ff00)|((b&255)<<16)|((b>>16)&255);
        buf[j]=(a&0xff00ff00)|((a&255)<<16)|((a>>16)&255);
    }
    return 1;
}

int gl_present(Machine *m)
{
    Driver *g=m->gpu;
    if(!g || !pixel_state() || m->d.width!=g->w || m->d.height!=g->h) return 0;
    m->gl_texture=NULL;
    if(m->live_gl && m->post_gpu && live_present(&g->live,m)){
        m->capture_gpu=gl_exact;
        return 1;
    }
    m->capture_gpu=g->fixed?capture_fixed:NULL;
    return gl_exact(m);
}
#endif
